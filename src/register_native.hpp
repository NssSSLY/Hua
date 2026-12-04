#pragma once

#include "hua/vm.hpp"
#include "hua/runtime_abi.hpp"
#include "x64_emitter.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hua::register_native {

enum class Op {
    Nop, Move, Neg, Not, Add, Subtract, Multiply, Divide, Remainder, And, Or, Xor, Shl, Shr,
    Less, LessEqual, Greater, GreaterEqual, Equal, NotEqual,
    ListLen, ListGet, ListSet, ListAppend,
    MapPutPrefixI, MapGetOrPrefixI, MapHasPrefixI, MapGetPrefixI,
    MapPutI, MapGetOrI, MapHasI, MapGetI,
    BufWriteStr, BufWriteInt,
    Jump, JumpFalse, JumpTrue, Return, Unknown
};

struct Instruction {
    Op op;
    unsigned dst, left, right;
    std::size_t target;
    unsigned weight{1};
    unsigned extra{0}; // 3rd scalar operand (e.g. value/fallback reg)
    unsigned aux{0};   // auxiliary slot (e.g. string slot index)
};

struct PlainInput {
    unsigned value_reg;
    const PlainRecordLayout* layout;
    unsigned field_count;
    unsigned dst_scalar_base;
    bool written{false};
};

struct ListInput {
    unsigned value_reg;
    bool written{false};
    unsigned appends_per_iter{0};
};

struct MapInput {
    unsigned value_reg;
    std::uint8_t key_kind{0}; // 1=int, 2=string
    bool written{false};
    bool unique_counted_keys{false};
};

struct BufInput {
    unsigned value_reg;
    bool written{false};
};

struct StrInput {
    bool is_const{false};
    unsigned value_reg{0};
    std::string literal;
};

struct BufferBatch {
    unsigned slot;
    std::string iteration_text;
};

struct RangeGuard {
    unsigned step_reg;
    unsigned done_reg;
};

inline bool branch(Op op) { return op == Op::Jump || op == Op::JumpFalse || op == Op::JumpTrue; }

class ScalarLoop {
public:
    struct Result {
        std::int64_t value{};
        std::uint64_t steps{};
        bool exited_loop{false};   // true: resume interpreter at back_edge + 1
        bool deopt_commit{false};  // true: partial state committed, resume interpreter at header
    };

    static std::unique_ptr<ScalarLoop> compile(std::span<const Instruction> code,
                                               std::span<const std::int64_t> constants,
                                               std::size_t constant_base,
                                               std::size_t orig_scalar_count,
                                               std::size_t param_count,
                                               std::vector<PlainInput> plain_inputs,
                                               std::vector<ListInput> list_inputs,
                                               std::vector<MapInput> map_inputs,
                                               std::vector<BufInput> buf_inputs,
                                               std::vector<StrInput> str_inputs,
                                               std::vector<RangeGuard> range_guards,
                                               unsigned min_call_headroom,
                                               std::size_t header, std::size_t back_edge,
                                               bool return_mode) {
#if !HUA_X64_JIT_SUPPORTED
        (void)code; (void)constants; (void)constant_base; (void)orig_scalar_count;
        (void)param_count; (void)plain_inputs; (void)list_inputs; (void)map_inputs;
        (void)buf_inputs; (void)str_inputs; (void)range_guards;
        (void)min_call_headroom; (void)header; (void)back_edge; (void)return_mode;
        return {};
#else
        if (code.size() > 512 || constant_base > 64 || param_count > constant_base ||
            orig_scalar_count > param_count) return {};
        if (header >= back_edge || back_edge >= code.size() ||
            code[back_edge].op != Op::Jump || code[back_edge].target != header) return {};
        const std::size_t exit = back_edge + 1;
        if (return_mode && (exit >= code.size() || code.back().op != Op::Return)) return {};
        const std::size_t region_end = return_mode ? code.size() : exit;

        for (std::size_t pc = header; pc < region_end; ++pc) {
            if (!branch(code[pc].op) || pc == back_edge) continue;
            const auto target = code[pc].target;
            if (target <= pc || target > region_end || (pc < exit && target > exit)) return {};
            if (return_mode && target >= region_end) return {};
        }

        const auto trip = trip_bound(code, constants, constant_base, header, back_edge);
        const bool uniform = trip && trip->iteration_steps != 0;
        const auto facts = ranges(code, constants, constant_base, header, trip);

        bool has_side_effects = false;
        for (const auto& li : list_inputs) if (li.written) has_side_effects = true;
        for (const auto& mi : map_inputs) if (mi.written) has_side_effects = true;
        for (const auto& bi : buf_inputs) if (bi.written) has_side_effects = true;

        // Stage repeatable text only for a straight-line, proved non-trapping loop.
        // The buffer is updated after the machine code completes successfully.
        std::optional<BufferBatch> buffer_batch;
        if (uniform && !return_mode && buf_inputs.size() == 1 &&
            list_inputs.empty() && map_inputs.empty()) {
            std::string text;
            bool repeatable = true;
            for (std::size_t pc = header + 2; pc < back_edge - 1; ++pc) {
                const auto& ins = code[pc];
                if (ins.op == Op::BufWriteStr && ins.left == 0 && ins.aux < str_inputs.size() &&
                    str_inputs[ins.aux].is_const &&
                    str_inputs[ins.aux].literal.size() <= 16384 - text.size()) {
                    text += str_inputs[ins.aux].literal;
                } else if (branch(ins.op) || op_may_trap(ins, constants, constant_base, facts, pc)) {
                    repeatable = false;
                    break;
                }
            }
            if (repeatable && !text.empty()) buffer_batch = BufferBatch{0, std::move(text)};
        }

        bool has_rt_calls = false;
        for (std::size_t pc = header; pc < region_end; ++pc) {
            switch (code[pc].op) {
            case Op::MapPutPrefixI: case Op::MapGetOrPrefixI: case Op::MapHasPrefixI: case Op::MapGetPrefixI:
            case Op::MapPutI: case Op::MapGetOrI: case Op::MapHasI: case Op::MapGetI:
                has_rt_calls = true; break;
            case Op::BufWriteStr:
                if (!buffer_batch) has_rt_calls = true;
                break;
            case Op::BufWriteInt:
                has_rt_calls = true; break;
            default: break;
            }
        }

        if (has_side_effects && !buffer_batch) {
            // The fallback restarts at the iteration header. Native writes must finish
            // the iteration without any subsequent deopt. Emit the suffix in the VM.
            if (!uniform || return_mode) return {};
            const std::uint64_t live_hdr = live_after(code, constant_base, header, region_end);
            bool seen_mut_live = false;
            bool seen_container_write = false;
            for (std::size_t pc = header + 2; pc < back_edge - 1; ++pc) {
                const auto& ins = code[pc];
                if (ins.op == Op::Nop || branch(ins.op) || ins.op == Op::Return) continue;
                const bool may_trap = op_may_trap(ins, constants, constant_base, facts, pc);
                const bool is_mut = ins.op == Op::ListSet || ins.op == Op::ListAppend ||
                                    ins.op == Op::MapPutPrefixI || ins.op == Op::MapPutI ||
                                    ins.op == Op::BufWriteStr || ins.op == Op::BufWriteInt;
                if ((may_trap || is_mut) && (seen_mut_live || seen_container_write)) return {};
                seen_container_write |= is_mut;
                if (ins.op != Op::BufWriteStr && ins.op != Op::BufWriteInt &&
                    ins.op != Op::MapPutPrefixI && ins.op != Op::MapPutI && ins.dst < constant_base) {
                    if (live_hdr & (std::uint64_t{1} << ins.dst)) seen_mut_live = true;
                }
            }
        }

        // Validate container slot indices and count per-list appends.
        for (auto& li : list_inputs) li.appends_per_iter = 0;
        for (std::size_t pc = header; pc < back_edge; ++pc) {
            const auto& ins = code[pc];
            if (ins.op == Op::ListAppend) {
                if (ins.left >= list_inputs.size()) return {};
                ++list_inputs[ins.left].appends_per_iter;
            } else if (ins.op == Op::ListSet || ins.op == Op::ListGet || ins.op == Op::ListLen) {
                if (ins.left >= list_inputs.size()) return {};
            } else if (ins.op == Op::MapPutPrefixI || ins.op == Op::MapGetOrPrefixI ||
                       ins.op == Op::MapHasPrefixI || ins.op == Op::MapGetPrefixI) {
                if (ins.left >= map_inputs.size() || ins.aux >= str_inputs.size()) return {};
            } else if (ins.op == Op::MapPutI || ins.op == Op::MapGetOrI ||
                       ins.op == Op::MapHasI || ins.op == Op::MapGetI) {
                if (ins.left >= map_inputs.size()) return {};
                if (ins.op == Op::MapPutI && uniform && ins.right == trip->counter)
                    map_inputs[ins.left].unique_counted_keys = true;
            } else if (ins.op == Op::BufWriteStr) {
                if (ins.left >= buf_inputs.size() || ins.aux >= str_inputs.size()) return {};
            } else if (ins.op == Op::BufWriteInt) {
                if (ins.left >= buf_inputs.size()) return {};
            }
        }

        X64Codegen cg{code, constants, constant_base, param_count,
                      facts, trip, uniform, return_mode, has_side_effects, has_rt_calls,
                      header, back_edge, exit, region_end, buffer_batch.has_value()};
        if (!cg.emit_function()) return {};

        void* entry = x64::CodeArena::instance().publish(cg.e.buf);
        if (!entry) return {};

        auto loop = std::unique_ptr<ScalarLoop>(new ScalarLoop);
        loop->entry_ = reinterpret_cast<NativeEntry>(entry);
        loop->trip_ = trip;
        loop->orig_scalar_count_ = orig_scalar_count;
        loop->param_count_ = param_count;
        loop->plain_inputs_ = std::move(plain_inputs);
        loop->list_inputs_ = std::move(list_inputs);
        loop->map_inputs_ = std::move(map_inputs);
        loop->buf_inputs_ = std::move(buf_inputs);
        loop->buffer_batch_ = std::move(buffer_batch);
        loop->str_inputs_ = std::move(str_inputs);
        loop->range_guards_ = std::move(range_guards);
        loop->min_call_headroom_ = min_call_headroom;
        loop->return_mode_ = return_mode;
        loop->has_side_effects_ = has_side_effects;
        loop->regs_buf_.resize(param_count);
        loop->list_headers_.resize(loop->list_inputs_.size());
        loop->map_headers_.resize(loop->map_inputs_.size());
        loop->buf_headers_.resize(loop->buf_inputs_.size());
        loop->str_views_.resize(loop->str_inputs_.size());
        for (std::size_t k = 0; k < loop->str_inputs_.size(); ++k) {
            if (loop->str_inputs_[k].is_const)
                loop->str_views_[k] = HuaStr::from_view(loop->str_inputs_[k].literal);
        }
        return loop;
#endif
    }

    std::optional<Result> resume(RegisterValue* registers, Value* values,
                                 std::uint64_t remaining, std::size_t call_headroom,
                                 ExecutionMetrics* metrics) {
#if !HUA_X64_JIT_SUPPORTED
        (void)registers; (void)values; (void)remaining; (void)call_headroom; (void)metrics;
        return {};
#else
        constexpr auto limit = std::numeric_limits<std::int64_t>::max() - 512;
        if (remaining == 0 || call_headroom < min_call_headroom_) return {};
        for (const auto& g : range_guards_) {
            if (registers[g.step_reg].i != 1 || registers[g.done_reg].i != 0) return {};
        }
        std::uint64_t visits = 0;
        if (trip_) {
            const auto start = registers[trip_->counter].i;
            const auto limit_val = trip_->limit_const ? *trip_->limit_const : registers[trip_->limit_reg].i;
            if (start < 0 || limit_val <= 0) return {};
            if (!trip_->limit_const && limit_val > (1LL << 30)) return {};
            visits = start < limit_val ? static_cast<std::uint64_t>(limit_val - start) : 0;
            if (remaining / trip_->max_steps <= visits) return {};
        }

        // Validate and bind List<int> inputs.
        constexpr std::uint64_t kMaxListItems = 1'000'000;
        std::array<std::size_t, 16> saved_lens{};
        if (list_inputs_.size() > saved_lens.size()) return {};
        for (std::size_t k = 0; k < list_inputs_.size(); ++k) {
            const auto& in = list_inputs_[k];
            auto* lv = hua::get_if<ListValue>(&values[in.value_reg].data);
            if (!lv || !lv->data || !lv->data->int_storage) return {};
            if (in.written && !lv->writable) return {};
            // Reject aliasing when at least one alias is written.
            for (std::size_t j = 0; j < k; ++j) {
                if (list_headers_[j].owner == lv->data.get() && (in.written || list_inputs_[j].written))
                    return {};
            }
            const std::size_t cur_len = lv->data->ints.size();
            saved_lens[k] = cur_len;
            if (in.appends_per_iter > 0) {
                const std::uint64_t added = visits * in.appends_per_iter;
                if (added > kMaxListItems || cur_len > kMaxListItems - added) return {};
            }
            auto& h = list_headers_[k];
            h.data = lv->data->ints.data();
            h.len = static_cast<std::uint64_t>(cur_len);
            h.cap = static_cast<std::uint64_t>(lv->data->ints.size());
            h.revision = lv->data->revision;
            h.owner = lv->data.get();
            h.int_fast = 1;
            h.writable = lv->writable ? 1 : 0;
        }

        // Validate and bind Map inputs.
        for (std::size_t k = 0; k < map_inputs_.size(); ++k) {
            const auto& in = map_inputs_[k];
            auto* mv = hua::get_if<MapValue>(&values[in.value_reg].data);
            if (!mv || !mv->data) return {};
            if (in.written && !mv->writable) return {};
            if (in.key_kind == 1 && mv->data->key_type != "int") return {};
            if (in.key_kind == 2 && mv->data->key_type != "string") return {};
            if (mv->data->item_type != "int") return {};
            for (std::size_t j = 0; j < k; ++j) {
                if (map_headers_[j].owner == mv->data.get() && (in.written || map_inputs_[j].written))
                    return {};
            }
            auto& h = map_headers_[k];
            h.owner = mv->data.get();
            h.index = nullptr;
            h.mask = 0;
            h.len = static_cast<std::uint64_t>(mv->data->entries.size());
            h.key_kind = in.key_kind;
            h.val_kind = 1;
            h.writable = mv->writable ? 1 : 0;
        }

        // Validate and bind Buffer inputs.
        for (std::size_t k = 0; k < buf_inputs_.size(); ++k) {
            const auto& in = buf_inputs_[k];
            auto* bv = hua::get_if<BufferValue>(&values[in.value_reg].data);
            if (!bv || !bv->data) return {};
            if (in.written && !bv->writable) return {};
            auto& h = buf_headers_[k];
            h.owner = bv->data.get();
            h.len = static_cast<std::uint64_t>(bv->data->size());
            h.writable = bv->writable ? 1 : 0;
        }

        // Bind dynamic string inputs (constant strings are already populated at compile time).
        for (std::size_t k = 0; k < str_inputs_.size(); ++k) {
            if (str_inputs_[k].is_const) continue;
            const auto* s = hua::string_data(&values[str_inputs_[k].value_reg].data);
            if (!s) return {};
            str_views_[k] = HuaStr::from_view(*s);
        }

        // Validate and unpack PlainRecord inputs.
        for (const auto& in : plain_inputs_) {
            const auto* p = cget_if<PlainRecord>(&values[in.value_reg].data);
            if (!p || p->layout.get() != in.layout) return {};
            for (unsigned f = 0; f < in.field_count; ++f)
                regs_buf_[in.dst_scalar_base + f] = static_cast<std::int64_t>(p->cells[f]);
        }
        for (std::size_t i = 0; i < orig_scalar_count_; ++i)
            regs_buf_[i] = std::bit_cast<std::int64_t>(registers[i]);

        // Reserve only for counted loops that store distinct induction-variable keys.
        for (std::size_t k = 0; k < map_inputs_.size(); ++k) {
            if (map_inputs_[k].unique_counted_keys && visits > 0) {
                auto* map = static_cast<MapData*>(map_headers_[k].owner);
                constexpr std::uint64_t max_entries = 1'000'000;
                const auto capacity = map_headers_[k].len + visits;
                if (capacity <= max_entries) {
                    try { map->entries.reserve_int_values(static_cast<std::size_t>(capacity)); }
                    catch (const std::bad_alloc&) { return {}; }
                }
            }
        }
        if (buffer_batch_) {
            constexpr std::size_t max_buffer_bytes = 128 * 1024 * 1024;
            const auto& header = buf_headers_[buffer_batch_->slot];
            if (header.len > max_buffer_bytes ||
                visits > (max_buffer_bytes - header.len) / buffer_batch_->iteration_text.size()) return {};
        }

        // Pre-grow append lists once all guards have passed.
        for (std::size_t k = 0; k < list_inputs_.size(); ++k) {
            const auto& in = list_inputs_[k];
            if (in.appends_per_iter > 0 && visits > 0) {
                auto* list = static_cast<ListData*>(list_headers_[k].owner);
                const std::size_t target = saved_lens[k] + static_cast<std::size_t>(visits * in.appends_per_iter);
                try { list->ints.resize(target); }
                catch (const std::bad_alloc&) {
                    for (std::size_t j = 0; j < k; ++j) {
                        if (list_inputs_[j].appends_per_iter > 0)
                            static_cast<ListData*>(list_headers_[j].owner)->ints.resize(saved_lens[j]);
                    }
                    return {};
                }
                list_headers_[k].data = list->ints.data();
                list_headers_[k].cap = static_cast<std::uint64_t>(target);
            }
        }

        NativeVmCtx ctx{};
        ctx.regs = regs_buf_.data();
        ctx.step_limit = static_cast<std::int64_t>(std::min(remaining, static_cast<std::uint64_t>(limit)));
        ctx.steps_out = 0;
        ctx.result_out = 0;
        ctx.lists = list_headers_.empty() ? nullptr : list_headers_.data();
        ctx.maps = map_headers_.empty() ? nullptr : map_headers_.data();
        ctx.bufs = buf_headers_.empty() ? nullptr : buf_headers_.data();
        ctx.strings = str_views_.empty() ? nullptr : str_views_.data();

        const int rc = entry_(&ctx);
        if (buffer_batch_) {
            if (rc != 1 || ctx.steps_out <= 0 || static_cast<std::uint64_t>(ctx.steps_out) > remaining)
                return {};
            const auto& text = buffer_batch_->iteration_text;
            auto& out = *static_cast<std::string*>(buf_headers_[buffer_batch_->slot].owner);
            const auto added = static_cast<std::size_t>(visits) * text.size();
            if (added) {
                const auto old_size = out.size();
                try { out.resize(old_size + added); }
                catch (const std::bad_alloc&) { return {}; }
                char* tail = out.data() + old_size;
                std::memcpy(tail, text.data(), text.size());
                for (auto filled = text.size(); filled < added;) {
                    const auto copy = std::min(filled, added - filled);
                    std::memcpy(tail + filled, tail, copy);
                    filled += copy;
                }
            }
        }
        if (metrics) {
            ++metrics->native_loop_entries;
            if (rc != 1) ++metrics->native_loop_deopts;
            if (rc != 0) metrics->native_loop_steps += static_cast<std::uint64_t>(ctx.steps_out);
        }

        if (rc == 0) {
            // Clean deopt: restore any pre-resized append lists.
            for (std::size_t k = 0; k < list_inputs_.size(); ++k) {
                if (list_inputs_[k].appends_per_iter > 0 && visits > 0) {
                    static_cast<ListData*>(list_headers_[k].owner)->ints.resize(saved_lens[k]);
                }
            }
            return {};
        }

        // Sync mutated List<int> headers back to ListData.
        for (std::size_t k = 0; k < list_inputs_.size(); ++k) {
            if (list_inputs_[k].written) {
                auto* list = static_cast<ListData*>(list_headers_[k].owner);
                list->ints.resize(static_cast<std::size_t>(list_headers_[k].len));
                list->revision = list_headers_[k].revision;
            }
        }

        if (rc == 2) {
            // Partial-commit deopt: write back iteration-boundary scalar regs & steps, resume at header.
            for (std::size_t i = 0; i < orig_scalar_count_; ++i)
                registers[i].i = regs_buf_[i];
            for (const auto& in : plain_inputs_) {
                if (!in.written) continue;
                if (auto* p = hua::get_if<PlainRecord>(&values[in.value_reg].data)) {
                    for (unsigned f = 0; f < in.field_count; ++f)
                        p->cells[f] = std::bit_cast<std::uint64_t>(regs_buf_[in.dst_scalar_base + f]);
                }
            }
            return Result{0, static_cast<std::uint64_t>(ctx.steps_out), false, true};
        }

        // rc == 1: normal completion.
        if (ctx.steps_out <= 0 || static_cast<std::uint64_t>(ctx.steps_out) > remaining) return {};
        if (!return_mode_) {
            for (std::size_t i = 0; i < orig_scalar_count_; ++i)
                registers[i].i = regs_buf_[i];
            for (const auto& in : plain_inputs_) {
                if (!in.written) continue;
                if (auto* p = hua::get_if<PlainRecord>(&values[in.value_reg].data)) {
                    for (unsigned f = 0; f < in.field_count; ++f)
                        p->cells[f] = std::bit_cast<std::uint64_t>(regs_buf_[in.dst_scalar_base + f]);
                }
            }
            return Result{0, static_cast<std::uint64_t>(ctx.steps_out), true, false};
        }
        return Result{ctx.result_out, static_cast<std::uint64_t>(ctx.steps_out), false, false};
#endif
    }

    unsigned min_call_headroom() const { return min_call_headroom_; }

private:
    using NativeEntry = int (*)(NativeVmCtx*);

    struct TripBound {
        unsigned counter;
        unsigned limit_reg;
        std::optional<std::int64_t> limit_const;
        std::size_t max_steps;
        unsigned iteration_steps;
        unsigned exit_steps;
    };

    static unsigned uniform_steps(std::span<const Instruction> code, std::size_t header, std::size_t back_edge) {
        std::vector<unsigned> cost(back_edge - header + 1);
        cost.back() = code[back_edge].weight;
        for (auto pc = back_edge; pc-- > header + 2;) {
            const auto& instruction = code[pc];
            const auto next = cost[pc + 1 - header];
            if (instruction.op == Op::Return) return 0;
            if (!branch(instruction.op)) { cost[pc - header] = next + instruction.weight; continue; }
            if (instruction.target <= pc || instruction.target > back_edge) return 0;
            const auto taken = cost[instruction.target - header];
            if (instruction.op != Op::Jump && taken != next) return 0;
            cost[pc - header] = taken + instruction.weight;
        }
        return cost[2] + code[header].weight + code[header + 1].weight;
    }

    static std::optional<TripBound> trip_bound(std::span<const Instruction> code,
                                               std::span<const std::int64_t> constants,
                                               std::size_t constant_base, std::size_t header, std::size_t back_edge) {
        if (back_edge - header < 3) return {};
        const auto& test = code[header];
        const auto& branch_test = code[header + 1];
        const auto& increment = code[back_edge - 1];
        if (test.op != Op::Less || test.left >= constant_base ||
            branch_test.op != Op::JumpFalse || branch_test.dst != test.dst || branch_test.target != back_edge + 1 ||
            test.dst == test.left || increment.op != Op::Add || increment.dst != test.left ||
            increment.left != test.left || increment.right < constant_base || constants[increment.right - constant_base] != 1)
            return {};
        std::optional<std::int64_t> limit_const;
        if (test.right >= constant_base) {
            const auto limit = constants[test.right - constant_base];
            if (limit <= 0) return {};
            limit_const = limit;
        } else if (test.right == test.left || test.right == test.dst) {
            return {};
        }
        for (auto pc = header + 2; pc < back_edge - 1; ++pc) {
            const auto& i = code[pc];
            if (branch(i.op)) {
                if (i.target == back_edge) return {};
            } else if (i.op != Op::Return && i.op != Op::Nop) {
                if (i.dst == test.left) return {};
                if (!limit_const && i.dst == test.right) return {};
            }
        }
        std::size_t total_weight = 1;
        for (const auto& i : code) total_weight += i.weight;
        const unsigned exit_steps = test.weight + branch_test.weight;
        return TripBound{test.left, test.right, limit_const, total_weight, uniform_steps(code, header, back_edge), exit_steps};
    }

    struct Range {
        static constexpr auto min = std::numeric_limits<std::int64_t>::min();
        static constexpr auto max = std::numeric_limits<std::int64_t>::max();
        std::int64_t low{min}, high{max};
        bool operator==(const Range&) const = default;
    };

    using Registers = std::vector<Range>;
    using Facts = std::vector<std::optional<Registers>>;

    static Range integer_range(Op op, Range left, Range right) {
        std::int64_t low, high;
        switch (op) {
        case Op::Neg:
            if (left.low > Range::min) return {-left.high, -left.low};
            break;
        case Op::Not:
            return {0, 1};
        case Op::Add:
            if (!__builtin_add_overflow(left.low, right.low, &low) &&
                !__builtin_add_overflow(left.high, right.high, &high)) return {low, high};
            break;
        case Op::Subtract:
            if (!__builtin_sub_overflow(left.low, right.high, &low) &&
                !__builtin_sub_overflow(left.high, right.low, &high)) return {low, high};
            break;
        case Op::Multiply: {
            std::int64_t p1, p2, p3, p4;
            if (!__builtin_mul_overflow(left.low, right.low, &p1) &&
                !__builtin_mul_overflow(left.low, right.high, &p2) &&
                !__builtin_mul_overflow(left.high, right.low, &p3) &&
                !__builtin_mul_overflow(left.high, right.high, &p4)) {
                return {std::min({p1, p2, p3, p4}), std::max({p1, p2, p3, p4})};
            }
            break;
        }
        case Op::And:
            if (left.low == left.high && right.low == right.high) {
                const auto value = left.low & right.low;
                return {value, value};
            }
            if (left.low == left.high && left.low >= 0) return {0, left.low};
            if (right.low == right.high && right.low >= 0) return {0, right.low};
            break;
        case Op::Shr:
            if (right.low == right.high && right.low >= 0 && right.low < 64) {
                return {left.low >> right.low, left.high >> right.low};
            }
            break;
        case Op::Remainder:
            if (right.low == right.high && right.low > 0) return {0, right.low - 1};
            break;
        case Op::Divide:
            if (right.low == right.high && right.low > 0 && left.low >= 0) return {left.low / right.low, left.high / right.low};
            break;
        case Op::ListLen:
        case Op::ListAppend:
            return {0, 1'000'000};
        case Op::ListSet:
            return {1, 1};
        case Op::Less: case Op::LessEqual: case Op::Greater: case Op::GreaterEqual:
        case Op::Equal: case Op::NotEqual: return {0, 1};
        default: break;
        }
        return {};
    }

    static bool op_may_trap(const Instruction& i, std::span<const std::int64_t> constants,
                            std::size_t constant_base, const Facts& facts, std::size_t pc) {
        auto bnd = [&](unsigned reg) -> Range {
            if (reg >= constant_base) return {constants[reg - constant_base], constants[reg - constant_base]};
            return facts[pc] ? (*facts[pc])[reg] : Range{};
        };
        switch (i.op) {
        case Op::Add: case Op::Subtract: case Op::Multiply:
            return integer_range(i.op, bnd(i.left), bnd(i.right)) == Range{};
        case Op::Neg:
            return bnd(i.left).low == Range::min;
        case Op::Shl:
            return true;
        case Op::Shr: {
            const auto sb = bnd(i.right);
            return sb.low < 0 || sb.high >= 64;
        }
        case Op::Divide: case Op::Remainder:
            return i.right < constant_base || constants[i.right - constant_base] <= 0;
        case Op::ListGet: case Op::ListSet:
        case Op::MapPutPrefixI: case Op::MapGetPrefixI:
        case Op::MapPutI: case Op::MapGetI:
        case Op::BufWriteStr: case Op::BufWriteInt:
            return true;
        default:
            return false;
        }
    }

    static std::uint64_t live_after(std::span<const Instruction> code, std::size_t constant_base,
                                    std::size_t join, std::size_t region_end) {
        std::vector<std::uint64_t> live(region_end + 1, 0ull);
        const auto bit = [&](unsigned reg) { return reg < constant_base ? (std::uint64_t{1} << reg) : 0ull; };
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto pc = region_end; pc-- > 0;) {
                const auto& i = code[pc];
                const auto next = pc + 1 <= region_end ? live[pc + 1] : 0ull;
                auto before = next;
                if (i.op == Op::Unknown) before = std::numeric_limits<std::uint64_t>::max();
                else if (i.op == Op::Nop) before = next;
                else if (i.op == Op::Return) before = bit(i.dst);
                else if (branch(i.op)) {
                    if (i.target > region_end) return std::numeric_limits<std::uint64_t>::max();
                    before = live[i.target];
                    if (i.op != Op::Jump) before |= next | bit(i.dst);
                } else if (i.op == Op::ListLen) {
                    before = next & ~bit(i.dst);
                } else if (i.op == Op::ListGet || i.op == Op::ListAppend ||
                           i.op == Op::MapHasPrefixI || i.op == Op::MapGetPrefixI ||
                           i.op == Op::MapHasI || i.op == Op::MapGetI) {
                    before = (next & ~bit(i.dst)) | bit(i.right);
                } else if (i.op == Op::ListSet || i.op == Op::MapGetOrPrefixI || i.op == Op::MapGetOrI) {
                    before = (next & ~bit(i.dst)) | bit(i.right) | bit(i.extra);
                } else if (i.op == Op::MapPutPrefixI || i.op == Op::MapPutI) {
                    before = next | bit(i.right) | bit(i.extra);
                } else if (i.op == Op::BufWriteStr) {
                    before = next;
                } else if (i.op == Op::BufWriteInt) {
                    before = next | bit(i.right);
                } else {
                    const bool unary = i.op == Op::Move || i.op == Op::Neg || i.op == Op::Not;
                    before = (next & ~bit(i.dst)) | bit(i.left) | (unary ? 0ull : bit(i.right));
                }
                if (before != live[pc]) { live[pc] = before; changed = true; }
            }
        }
        return live[join];
    }

    static Facts ranges(std::span<const Instruction> code, std::span<const std::int64_t> constants,
                        std::size_t constant_base, std::size_t header, const std::optional<TripBound>& trip) {
        Facts facts(code.size());
        if (std::any_of(code.begin() + header, code.end(), [](const Instruction& i) { return i.op == Op::Unknown; }))
            return facts;
        const bool clean_prefix = std::none_of(code.begin(), code.begin() + header, [](const Instruction& i) { return i.op == Op::Unknown; });
        std::vector<bool> target(code.size());
        std::vector<std::int64_t> thresholds{Range::min, -1, 0, 1, Range::max};
        for (const auto value : constants) {
            thresholds.push_back(value);
            if (value != Range::min) thresholds.push_back(value - 1);
            if (value != Range::max) thresholds.push_back(value + 1);
        }
        std::sort(thresholds.begin(), thresholds.end());
        for (const auto& i : code)
            if (branch(i.op) && i.target < code.size()) target[i.target] = true;

        const auto read = [&](const Registers& state, unsigned reg) {
            if (reg < constant_base) return state[reg];
            const auto value = constants[reg - constant_base];
            return Range{value, value};
        };
        std::vector<std::size_t> work;
        const auto clamp_header = [&](Registers& s) {
            if (trip) {
                s[trip->counter].low = std::max<std::int64_t>(s[trip->counter].low, 0);
                if (!trip->limit_const) {
                    s[trip->limit_reg].low = std::max<std::int64_t>(s[trip->limit_reg].low, 1);
                    s[trip->limit_reg].high = std::min<std::int64_t>(s[trip->limit_reg].high, 1LL << 30);
                }
            }
        };
        const auto merge = [&](std::size_t pc, Registers incoming) {
            if (pc >= code.size()) return;
            if (pc == header) clamp_header(incoming);
            auto& previous = facts[pc];
            if (!previous) {
                previous = incoming;
                work.push_back(pc);
                return;
            }
            bool changed = false;
            for (std::size_t reg = 0; reg < constant_base; ++reg) {
                auto& existing = (*previous)[reg];
                auto low = std::min(existing.low, incoming[reg].low);
                auto high = std::max(existing.high, incoming[reg].high);
                if (pc == header) {
                    if (low != existing.low) low = *std::prev(std::upper_bound(thresholds.begin(), thresholds.end(), low));
                    if (high != existing.high) high = *std::lower_bound(thresholds.begin(), thresholds.end(), high);
                }
                if (existing != Range{low, high}) { existing = {low, high}; changed = true; }
            }
            if (changed) work.push_back(pc);
        };

        if (clean_prefix) {
            Registers init(constant_base);
            if (trip && !trip->limit_const) init[trip->limit_reg] = {1, 1LL << 30};
            merge(0, init);
        } else {
            Registers init(constant_base);
            if (trip) {
                init[trip->counter] = {0, trip->limit_const ? *trip->limit_const : (1LL << 30)};
                if (!trip->limit_const) init[trip->limit_reg] = {1, 1LL << 30};
            }
            merge(header, init);
        }
        unsigned updates = 0;
        while (!work.empty()) {
            if (++updates > 16000) return Facts(code.size());
            const auto pc = work.back();
            work.pop_back();
            const auto& i = code[pc];
            auto state = *facts[pc];
            if (i.op == Op::Return) continue;
            if (i.op == Op::Nop) { merge(pc + 1, state); continue; }
            if (i.op == Op::Jump) { merge(i.target, state); continue; }
            if (i.op == Op::JumpFalse || i.op == Op::JumpTrue) {
                const auto successor = [&](std::size_t dest, bool truth) {
                    auto edge = state;
                    if (pc > 0 && !target[pc]) {
                        const auto& cmp = code[pc - 1];
                        if (cmp.op == Op::Less && cmp.dst == i.dst && cmp.dst != cmp.left &&
                            cmp.left < constant_base) {
                            const auto rhs = read(state, cmp.right);
                            auto& bound = edge[cmp.left];
                            if (truth) {
                                if (rhs.high == Range::min) return;
                                bound.high = std::min(bound.high, rhs.high - 1);
                            } else {
                                bound.low = std::max(bound.low, rhs.low);
                            }
                            if (bound.low > bound.high) return;
                        }
                    }
                    merge(dest, edge);
                };
                successor(i.target, i.op == Op::JumpTrue);
                successor(pc + 1, i.op == Op::JumpFalse);
            } else {
                if (i.dst < constant_base) {
                    if (i.op == Op::Move) state[i.dst] = read(state, i.left);
                    else if (i.op == Op::ListGet || i.op == Op::MapGetOrPrefixI || i.op == Op::MapGetPrefixI ||
                             i.op == Op::MapGetOrI || i.op == Op::MapGetI) state[i.dst] = Range{};
                    else if (i.op == Op::MapHasPrefixI || i.op == Op::MapHasI) state[i.dst] = {0, 1};
                    else if (i.op == Op::MapPutPrefixI || i.op == Op::MapPutI ||
                             i.op == Op::BufWriteStr || i.op == Op::BufWriteInt) { /* no scalar dst */ }
                    else if (i.op == Op::ListLen || i.op == Op::ListAppend || i.op == Op::ListSet)
                        state[i.dst] = integer_range(i.op, {}, {});
                    else if (i.op == Op::Neg || i.op == Op::Not) state[i.dst] = integer_range(i.op, read(state, i.left), {});
                    else state[i.dst] = integer_range(i.op, read(state, i.left), read(state, i.right));
                }
                merge(pc + 1, state);
            }
        }
        return facts;
    }

#if HUA_X64_JIT_SUPPORTED
    struct X64Codegen {
        using Reg = x64::Reg;
        using CC = x64::CC;
        using Label = x64::Label;

        std::span<const Instruction> code;
        std::span<const std::int64_t> constants;
        std::size_t constant_base;
        std::size_t param_count;
        const Facts& facts;
        const std::optional<TripBound>& trip;
        bool uniform;
        bool return_mode;
        bool has_side_effects;
        bool has_rt_calls;
        std::size_t header, back_edge, exit, region_end;
        bool batched_text;

        x64::X64Emitter e;
        // Virtual register location: either pinned to a physical GPR or spilled to [rsp + spill_off].
        struct Loc { bool in_reg{false}; Reg reg{Reg::RAX}; std::int32_t spill_off{0}; };
        std::vector<Loc> locs;
        std::int32_t frame_size{0};
        std::int32_t start_slot_off{0};   // saves initial counter for uniform step calculation
        std::int32_t scratch_out_off{0};  // 8B out-param slot for MapGet* helpers
        Label deopt_label;
        Label epilogue_label;

        static constexpr Reg kCtx = Reg::R15;
        static constexpr Reg kSteps = Reg::R14; // used in non-uniform loops
#if defined(_WIN32)
        static constexpr Reg kArg0 = Reg::RCX;
        static constexpr Reg kArg1 = Reg::RDX;
        static constexpr Reg kArg2 = Reg::R8;
        static constexpr Reg kArg3 = Reg::R9;
#else
        static constexpr Reg kArg0 = Reg::RDI;
        static constexpr Reg kArg1 = Reg::RSI;
        static constexpr Reg kArg2 = Reg::RDX;
        static constexpr Reg kArg3 = Reg::RCX;
#endif

        Range bounds(unsigned reg, std::size_t pc) const {
            if (reg >= constant_base) return {constants[reg - constant_base], constants[reg - constant_base]};
            return facts[pc] ? (*facts[pc])[reg] : Range{};
        }

        // Load virtual reg or constant into physical `dst` (may be RAX/RCX/RDX).
        Reg load_to(unsigned vreg, Reg scratch) {
            if (vreg >= constant_base) {
                e.mov_imm(scratch, constants[vreg - constant_base]);
                return scratch;
            }
            const auto& loc = locs[vreg];
            if (loc.in_reg) return loc.reg;
            e.mov_load(scratch, Reg::RSP, loc.spill_off);
            return scratch;
        }
        void load_into(unsigned vreg, Reg dst) {
            if (vreg >= constant_base) {
                e.mov_imm(dst, constants[vreg - constant_base]);
                return;
            }
            const auto& loc = locs[vreg];
            if (loc.in_reg) e.mov(dst, loc.reg);
            else e.mov_load(dst, Reg::RSP, loc.spill_off);
        }
        void store_from(unsigned vreg, Reg src) {
            const auto& loc = locs[vreg];
            if (loc.in_reg) e.mov(loc.reg, src);
            else e.mov_store(Reg::RSP, loc.spill_off, src);
        }

        void allocate_registers() {
            // Rank virtual registers by static reference frequency inside [header..region_end).
            std::vector<std::pair<unsigned, unsigned>> freq(constant_base);
            for (unsigned r = 0; r < constant_base; ++r) freq[r] = {0, r};
            auto bump = [&](unsigned r, unsigned w) {
                if (r < constant_base) freq[r].first += w;
            };
            for (std::size_t pc = header; pc < region_end; ++pc) {
                const auto& i = code[pc];
                const unsigned w = (pc < exit) ? 8u : 1u;
                if (i.op == Op::Nop || i.op == Op::Jump) continue;
                if (i.op == Op::Return || i.op == Op::JumpFalse || i.op == Op::JumpTrue) {
                    bump(i.dst, w);
                } else if (i.op == Op::ListLen) {
                    bump(i.dst, w);
                } else if (i.op == Op::ListGet || i.op == Op::ListAppend ||
                           i.op == Op::MapHasPrefixI || i.op == Op::MapGetPrefixI ||
                           i.op == Op::MapHasI || i.op == Op::MapGetI) {
                    bump(i.dst, w); bump(i.right, w);
                } else if (i.op == Op::ListSet || i.op == Op::MapGetOrPrefixI || i.op == Op::MapGetOrI) {
                    bump(i.dst, w); bump(i.right, w); bump(i.extra, w);
                } else if (i.op == Op::MapPutPrefixI || i.op == Op::MapPutI) {
                    bump(i.right, w); bump(i.extra, w);
                } else if (i.op == Op::BufWriteStr) {
                    // no scalar operands
                } else if (i.op == Op::BufWriteInt) {
                    bump(i.right, w);
                } else {
                    bump(i.dst, w); bump(i.left, w);
                    if (i.op != Op::Move && i.op != Op::Neg && i.op != Op::Not) bump(i.right, w);
                }
            }
            if (trip) {
                bump(trip->counter, 10000);
                if (!trip->limit_const) bump(trip->limit_reg, 5000);
            }
            std::sort(freq.begin(), freq.end(), [](auto a, auto b) { return a.first > b.first; });

            // When runtime C calls are present, restrict pinned GPRs to ABI callee-saved registers
            // so caller-saved argument registers never clobber live virtual registers.
            std::vector<Reg> pool;
            if (has_rt_calls) {
#if defined(_WIN32)
                pool = {Reg::RBX, Reg::RBP, Reg::RSI, Reg::RDI, Reg::R12, Reg::R13};
#else
                pool = {Reg::RBX, Reg::RBP, Reg::R12, Reg::R13};
#endif
            } else {
                pool = {Reg::RBX, Reg::RBP, Reg::RSI, Reg::RDI,
                        Reg::R12, Reg::R13, Reg::R8, Reg::R9, Reg::R10, Reg::R11};
            }
            if (uniform) pool.push_back(Reg::R14);

            locs.assign(constant_base, Loc{});
            std::int32_t next_spill = 32; // preserve 32B Win64 shadow space
            if (uniform) {
                start_slot_off = next_spill;
                next_spill += 8;
            }
            if (has_rt_calls) {
                scratch_out_off = next_spill;
                next_spill += 8;
            }
            std::size_t assigned = 0;
            for (const auto& [count, vreg] : freq) {
                if (count > 0 && assigned < pool.size()) {
                    locs[vreg] = {true, pool[assigned++], 0};
                } else {
                    locs[vreg] = {false, Reg::RAX, next_spill};
                    next_spill += 8;
                }
            }
            // Entry rsp is 8 mod 16; 8 callee-saved pushes keep rsp 8 mod 16.
            // Choose frame_size == 8 mod 16 so rsp is 16-byte aligned.
            frame_size = ((next_spill + 15) & ~15) + 8;
        }

        // Exact compile-time check for unsigned division/remainder by constant d >= 3:
        // q = (uint128(n) * M) >> (64 + shift)
        struct DivMagic { std::uint64_t magic; std::uint8_t shift; };
        static std::optional<DivMagic> compute_u64_magic(std::uint64_t d, std::uint64_t max_n) {
            if (d < 3) return {};
            const unsigned shift = static_cast<unsigned>(std::bit_width(d) - 1);
            const unsigned total = 64 + shift;
            const unsigned __int128 two_pow = static_cast<unsigned __int128>(1) << total;
            const unsigned __int128 m128 = (two_pow + d - 1) / d;
            if (m128 > 0xFFFFFFFFFFFFFFFFull) return {};
            const unsigned __int128 err = m128 * d - two_pow;
            if (err * static_cast<unsigned __int128>(max_n) >= two_pow) return {};
            return DivMagic{static_cast<std::uint64_t>(m128), static_cast<std::uint8_t>(shift)};
        }

        bool emit_function() {
            allocate_registers();

            // Prologue: save all Win64 callee-saved GPRs (8 pushes = 64B).
            e.push(Reg::RBX); e.push(Reg::RBP); e.push(Reg::RSI); e.push(Reg::RDI);
            e.push(Reg::R12); e.push(Reg::R13); e.push(Reg::R14); e.push(Reg::R15);
            e.sub_imm(Reg::RSP, frame_size);
#if defined(_WIN32)
            e.mov(kCtx, Reg::RCX);
#else
            e.mov(kCtx, Reg::RDI);
#endif
            // Load input registers from ctx->regs[0..param_count).
            e.mov_load(Reg::RAX, kCtx, 0); // ctx->regs
            for (std::size_t r = 0; r < param_count; ++r) {
                const auto disp = static_cast<std::int32_t>(r * 8);
                if (locs[r].in_reg) {
                    e.mov_load(locs[r].reg, Reg::RAX, disp);
                } else {
                    e.mov_load(Reg::RDX, Reg::RAX, disp);
                    e.mov_store(Reg::RSP, locs[r].spill_off, Reg::RDX);
                }
            }
            if (uniform) {
                const Reg ctr = load_to(trip->counter, Reg::RAX);
                e.mov_store(Reg::RSP, start_slot_off, ctr);
            } else {
                e.xor32(kSteps, kSteps);
            }

            // Emit loop + optional suffix.
            if (uniform && back_edge - header <= 64) {
                // 2x unrolled counted loop: while (ctr <= limit - 2) { body; body; } if (ctr < limit) { body; }
                Label pair_loop, pair_done, tail_done;
                e.bind(pair_loop);
                const Reg ctr = load_to(trip->counter, Reg::RAX);
                if (trip->limit_const) {
                    const std::int64_t lm2 = *trip->limit_const - 2;
                    if (x64::X64Emitter::fits_i32(lm2)) {
                        e.cmp_imm(ctr, static_cast<std::int32_t>(lm2));
                    } else {
                        e.mov_imm(Reg::RDX, lm2);
                        e.cmp(ctr, Reg::RDX);
                    }
                } else {
                    load_into(trip->limit_reg, Reg::RDX);
                    e.sub_imm(Reg::RDX, 2);
                    e.cmp(ctr, Reg::RDX);
                }
                e.jcc(CC::G, pair_done);
                if (!emit_region(header + 2, back_edge, false, nullptr)) return false;
                if (!emit_region(header + 2, back_edge, false, nullptr)) return false;
                e.jmp(pair_loop);

                e.bind(pair_done);
                const Reg ctr2 = load_to(trip->counter, Reg::RAX);
                if (trip->limit_const) {
                    if (x64::X64Emitter::fits_i32(*trip->limit_const)) {
                        e.cmp_imm(ctr2, static_cast<std::int32_t>(*trip->limit_const));
                    } else {
                        e.mov_imm(Reg::RDX, *trip->limit_const);
                        e.cmp(ctr2, Reg::RDX);
                    }
                } else {
                    const Reg lim = load_to(trip->limit_reg, Reg::RDX);
                    e.cmp(ctr2, lim);
                }
                e.jcc(CC::GE, tail_done);
                if (!emit_region(header + 2, back_edge, false, nullptr)) return false;
                e.bind(tail_done);
            } else {
                Label loop_exit;
                if (!emit_region(header, exit, !uniform, &loop_exit)) return false;
                e.bind(loop_exit);
            }

            // Compute uniform step count: steps = exit_steps + (ctr - start) * iteration_steps.
            if (uniform) {
                load_into(trip->counter, Reg::RAX);
                e.mov_load(Reg::RDX, Reg::RSP, start_slot_off);
                e.sub(Reg::RAX, Reg::RDX);
                e.imul_imm(Reg::RAX, Reg::RAX, static_cast<std::int32_t>(trip->iteration_steps));
                e.add_imm(Reg::RAX, static_cast<std::int32_t>(trip->exit_steps));
                e.mov_store(kCtx, 16, Reg::RAX); // ctx->steps_out
            } else {
                e.mov_store(kCtx, 16, kSteps);
            }

            if (return_mode) {
                // Suffix region [exit .. region_end): charge steps into ctx->steps_out via R14 (or load/store).
                if (uniform) {
                    // Load steps_out into RAX? Suffix may use RAX as scratch, so charge directly to [kCtx+16] or use a helper.
                    if (!emit_region(exit, region_end, true, nullptr, /*charge_mem=*/true)) return false;
                } else {
                    if (!emit_region(exit, region_end, true, nullptr, /*charge_mem=*/false)) return false;
                }
            } else {
                // Loop-only mode: write back all param_count registers to ctx->regs and return 1.
                emit_writeback_regs();
                e.mov_imm(Reg::RAX, 1);
                e.jmp(epilogue_label);
            }

            // Deopt handler.
            e.bind(deopt_label);
            if (has_side_effects && uniform) {
                // Partial-commit deopt: write back iteration-boundary regs & exact steps executed so far, return 2.
                emit_writeback_regs();
                load_into(trip->counter, Reg::RAX);
                e.mov_load(Reg::RDX, Reg::RSP, start_slot_off);
                e.sub(Reg::RAX, Reg::RDX);
                e.imul_imm(Reg::RAX, Reg::RAX, static_cast<std::int32_t>(trip->iteration_steps));
                e.mov_store(kCtx, 16, Reg::RAX);
                e.mov_imm(Reg::RAX, 2);
            } else {
                e.xor32(Reg::RAX, Reg::RAX); // return 0 (clean deopt)
            }

            // Epilogue.
            e.bind(epilogue_label);
            e.add_imm(Reg::RSP, frame_size);
            e.pop(Reg::R15); e.pop(Reg::R14); e.pop(Reg::R13); e.pop(Reg::R12);
            e.pop(Reg::RDI); e.pop(Reg::RSI); e.pop(Reg::RBP); e.pop(Reg::RBX);
            e.ret();
            return true;
        }

        void emit_writeback_regs() {
            e.mov_load(Reg::RCX, kCtx, 0); // ctx->regs
            for (std::size_t r = 0; r < param_count; ++r) {
                const auto disp = static_cast<std::int32_t>(r * 8);
                if (locs[r].in_reg) {
                    e.mov_store(Reg::RCX, disp, locs[r].reg);
                } else {
                    e.mov_load(Reg::RDX, Reg::RSP, locs[r].spill_off);
                    e.mov_store(Reg::RCX, disp, Reg::RDX);
                }
            }
        }

        bool emit_region(std::size_t first, std::size_t end, bool charge, Label* external_exit, bool charge_mem = false) {
            std::vector<Label> labels(end - first + 1);
            std::vector<bool> boundaries(end - first, false);
            boundaries[0] = true;
            for (std::size_t pc = first; pc < end; ++pc) {
                const auto& i = code[pc];
                if (branch(i.op) && i.target >= first && i.target < end)
                    boundaries[i.target - first] = true;
                if ((branch(i.op) || i.op == Op::Return) && pc + 1 < end)
                    boundaries[pc + 1 - first] = true;
            }
            auto target_label = [&](std::size_t target) -> Label* {
                if (target >= first && target <= end) return &labels[target - first];
                if (target == exit && external_exit) return external_exit;
                return nullptr;
            };

            for (std::size_t pc = first; pc < end; ++pc) {
                e.bind(labels[pc - first]);
                if (pc == header && !trip) {
                    // Check step budget at loop header.
                    e.cmp_rm(kSteps, kCtx, 8); // cmp steps, [ctx+8]
                    e.jcc(CC::A, deopt_label); // unsigned > limit -> deopt
                }
                if (charge && boundaries[pc - first]) {
                    std::size_t next_pc = pc + 1;
                    while (next_pc < end && !boundaries[next_pc - first]) ++next_pc;
                    std::int64_t block_weight = 0;
                    for (std::size_t k = pc; k < next_pc; ++k) block_weight += code[k].weight;
                    if (block_weight > 0) {
                        if (charge_mem) {
                            e.mov_load(Reg::RAX, kCtx, 16);
                            e.add_imm(Reg::RAX, static_cast<std::int32_t>(block_weight));
                            e.mov_store(kCtx, 16, Reg::RAX);
                        } else {
                            e.add_imm(kSteps, static_cast<std::int32_t>(block_weight));
                        }
                    }
                }
                if (!emit_ins(code[pc], pc, target_label, charge_mem)) return false;
            }
            e.bind(labels[end - first]);
            return true;
        }

        static CC cmp_cc(Op op) {
            switch (op) {
            case Op::Less: return CC::L;
            case Op::LessEqual: return CC::LE;
            case Op::Greater: return CC::G;
            case Op::GreaterEqual: return CC::GE;
            case Op::Equal: return CC::E;
            case Op::NotEqual: return CC::NE;
            default: return CC::E;
            }
        }

        template <class ResolveLabel>
        bool emit_ins(const Instruction& i, std::size_t pc, const ResolveLabel& resolve, bool charge_mem) {
            if (i.op == Op::Nop) return true;
            if (i.op == Op::Jump) {
                Label* dst = resolve(i.target);
                if (!dst) return false;
                e.jmp(*dst);
                return true;
            }
            if (i.op == Op::JumpFalse || i.op == Op::JumpTrue) {
                Label* dst = resolve(i.target);
                if (!dst) return false;
                const Reg cond = load_to(i.dst, Reg::RAX);
                e.test(cond, cond);
                e.jcc(i.op == Op::JumpFalse ? CC::E : CC::NE, *dst);
                return true;
            }
            if (i.op == Op::Return) {
                load_into(i.dst, Reg::RAX);
                e.mov_store(kCtx, 24, Reg::RAX); // ctx->result_out
                if (!charge_mem && !uniform) e.mov_store(kCtx, 16, kSteps);
                e.mov_imm(Reg::RAX, 1);
                e.jmp(epilogue_label);
                return true;
            }
            if (i.op == Op::MapPutPrefixI) {
                e.mov_load(kArg0, kCtx, 40);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaMapHeader)));
                e.mov_load(kArg1, kCtx, 56);
                if (i.aux > 0) e.add_imm(kArg1, static_cast<std::int32_t>(i.aux * sizeof(HuaStr)));
                load_into(i.right, kArg2);
                load_into(i.extra, kArg3);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_map_put_prefix_i64));
                e.call_reg(Reg::RAX);
                e.test(Reg::RAX, Reg::RAX);
                e.jcc(CC::E, deopt_label);
                return true;
            }
            if (i.op == Op::MapPutI) {
                e.mov_load(kArg0, kCtx, 40);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaMapHeader)));
                load_into(i.right, kArg1);
                load_into(i.extra, kArg2);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_map_put_i64));
                e.call_reg(Reg::RAX);
                e.test(Reg::RAX, Reg::RAX);
                e.jcc(CC::E, deopt_label);
                return true;
            }
            if (i.op == Op::BufWriteStr) {
                if (batched_text) return true;
                e.mov_load(kArg0, kCtx, 48);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaBufHeader)));
                e.mov_load(kArg1, kCtx, 56);
                if (i.aux > 0) e.add_imm(kArg1, static_cast<std::int32_t>(i.aux * sizeof(HuaStr)));
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_buf_write_str));
                e.call_reg(Reg::RAX);
                e.test(Reg::RAX, Reg::RAX);
                e.jcc(CC::E, deopt_label);
                return true;
            }
            if (i.op == Op::BufWriteInt) {
                e.mov_load(kArg0, kCtx, 48);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaBufHeader)));
                load_into(i.right, kArg1);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_buf_write_int));
                e.call_reg(Reg::RAX);
                e.test(Reg::RAX, Reg::RAX);
                e.jcc(CC::E, deopt_label);
                return true;
            }
            if (i.dst >= constant_base) return false;

            switch (i.op) {
            case Op::Move: {
                if (locs[i.dst].in_reg) load_into(i.left, locs[i.dst].reg);
                else { load_into(i.left, Reg::RAX); store_from(i.dst, Reg::RAX); }
                return true;
            }
            case Op::Not: {
                const Reg src = load_to(i.left, Reg::RAX);
                e.test(src, src);
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                e.setcc_zext(CC::E, dst);
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::Neg: {
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                load_into(i.left, dst);
                e.neg(dst);
                if (bounds(i.left, pc).low == Range::min) e.jcc(CC::O, deopt_label);
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::Add:
            case Op::Subtract: {
                const bool add = i.op == Op::Add;
                const bool safe = integer_range(i.op, bounds(i.left, pc), bounds(i.right, pc)) != Range{};
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                if (i.right >= constant_base && x64::X64Emitter::fits_i32(constants[i.right - constant_base])) {
                    load_into(i.left, dst);
                    const auto imm = static_cast<std::int32_t>(constants[i.right - constant_base]);
                    if (add) e.add_imm(dst, imm); else e.sub_imm(dst, imm);
                } else {
                    const Reg rhs = load_to(i.right, Reg::RDX);
                    if (dst == rhs) {
                        load_into(i.left, Reg::RAX);
                        if (add) e.add(Reg::RAX, rhs); else e.sub(Reg::RAX, rhs);
                        if (!safe) e.jcc(CC::O, deopt_label);
                        store_from(i.dst, Reg::RAX);
                        return true;
                    }
                    load_into(i.left, dst);
                    if (add) e.add(dst, rhs); else e.sub(dst, rhs);
                }
                if (!safe) e.jcc(CC::O, deopt_label);
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::Multiply: {
                const bool safe = integer_range(i.op, bounds(i.left, pc), bounds(i.right, pc)) != Range{};
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                if (i.right >= constant_base && x64::X64Emitter::fits_i32(constants[i.right - constant_base])) {
                    const Reg lhs = load_to(i.left, Reg::RAX);
                    e.imul_imm(dst, lhs, static_cast<std::int32_t>(constants[i.right - constant_base]));
                } else if (i.left >= constant_base && x64::X64Emitter::fits_i32(constants[i.left - constant_base])) {
                    const Reg rhs = load_to(i.right, Reg::RAX);
                    e.imul_imm(dst, rhs, static_cast<std::int32_t>(constants[i.left - constant_base]));
                } else {
                    const Reg rhs = load_to(i.right, Reg::RDX);
                    if (dst == rhs) {
                        load_into(i.left, Reg::RAX);
                        e.imul(Reg::RAX, rhs);
                        if (!safe) e.jcc(CC::O, deopt_label);
                        store_from(i.dst, Reg::RAX);
                        return true;
                    }
                    load_into(i.left, dst);
                    e.imul(dst, rhs);
                }
                if (!safe) e.jcc(CC::O, deopt_label);
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::Divide:
            case Op::Remainder: {
                if (i.right < constant_base || constants[i.right - constant_base] <= 0) return false;
                const std::int64_t d = constants[i.right - constant_base];
                const auto dividend = bounds(i.left, pc);
                const bool is_rem = i.op == Op::Remainder;
                if (dividend.low >= 0) {
                    const auto du = static_cast<std::uint64_t>(d);
                    if (d == 1) {
                        if (is_rem) {
                            const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                            e.xor32(dst, dst);
                            if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                        } else {
                            if (locs[i.dst].in_reg) load_into(i.left, locs[i.dst].reg);
                            else { load_into(i.left, Reg::RAX); store_from(i.dst, Reg::RAX); }
                        }
                        return true;
                    }
                    if (std::has_single_bit(du)) {
                        const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                        load_into(i.left, dst);
                        if (is_rem) {
                            if (x64::X64Emitter::fits_i32(d - 1)) e.and_imm(dst, static_cast<std::int32_t>(d - 1));
                            else { e.mov_imm(Reg::RCX, d - 1); e.and_(dst, Reg::RCX); }
                        } else {
                            e.shr_imm(dst, static_cast<std::uint8_t>(std::countr_zero(du)));
                        }
                        if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                        return true;
                    }
                    // Fast multiplicative inverse for constant unsigned division/modulo.
                    if (const auto magic = compute_u64_magic(du, static_cast<std::uint64_t>(dividend.high))) {
                        load_into(i.left, Reg::RAX);
                        if (is_rem) {
                            // Keep original dividend in RCX? No, mul needs RCX for magic; save dividend?
                            // If i.left is in a GPR != dst, we can re-read it after mul, else save in RAX->...
                            // Wait: RAX is overwritten by mul_u64; use RCX for magic, then if i.left is spilled or == i.dst, reload or save.
                            // Simplest: push/no! Never touch RSP. Compute q in RDX, then reload i.left into RAX if needed!
                            const bool alias_dst = (i.left < constant_base && i.left == i.dst);
                            if (alias_dst) {
                                // Save original dividend in [rsp + 0] (Win64 shadow space scratch, never live across call).
                                e.mov_store(Reg::RSP, 0, Reg::RAX);
                            }
                            e.mov_imm(Reg::RCX, static_cast<std::int64_t>(magic->magic));
                            e.mul_u64(Reg::RCX); // rdx = high64(rax * magic)
                            if (magic->shift > 0) e.shr_imm(Reg::RDX, magic->shift);
                            if (x64::X64Emitter::fits_i32(d)) e.imul_imm(Reg::RDX, Reg::RDX, static_cast<std::int32_t>(d));
                            else { e.mov_imm(Reg::RCX, d); e.imul(Reg::RDX, Reg::RCX); }
                            if (alias_dst) e.mov_load(Reg::RAX, Reg::RSP, 0);
                            else load_into(i.left, Reg::RAX);
                            e.sub(Reg::RAX, Reg::RDX);
                            store_from(i.dst, Reg::RAX);
                        } else {
                            e.mov_imm(Reg::RCX, static_cast<std::int64_t>(magic->magic));
                            e.mul_u64(Reg::RCX);
                            if (magic->shift > 0) e.shr_imm(Reg::RDX, magic->shift);
                            store_from(i.dst, Reg::RDX);
                        }
                        return true;
                    }
                    // Fallback: hardware unsigned divide.
                    load_into(i.left, Reg::RAX);
                    e.xor32(Reg::RDX, Reg::RDX);
                    e.mov_imm(Reg::RCX, d);
                    if (dividend.high <= 0xFFFFFFFFll && d <= 0xFFFFFFFFll) e.div32(Reg::RCX);
                    else e.div64(Reg::RCX);
                    store_from(i.dst, is_rem ? Reg::RDX : Reg::RAX);
                    return true;
                }
                // General signed floored division / modulo (d > 0).
                load_into(i.left, Reg::RAX);
                e.cqo();
                e.mov_imm(Reg::RCX, d);
                e.idiv(Reg::RCX); // rax = trunc_q, rdx = trunc_r
                Label non_neg;
                e.test(Reg::RDX, Reg::RDX);
                e.jcc(CC::GE, non_neg);
                if (is_rem) e.add(Reg::RDX, Reg::RCX);
                else e.sub_imm(Reg::RAX, 1);
                e.bind(non_neg);
                store_from(i.dst, is_rem ? Reg::RDX : Reg::RAX);
                return true;
            }
            case Op::And: case Op::Or: case Op::Xor: {
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                if (i.right >= constant_base && x64::X64Emitter::fits_i32(constants[i.right - constant_base])) {
                    load_into(i.left, dst);
                    const auto imm = static_cast<std::int32_t>(constants[i.right - constant_base]);
                    if (i.op == Op::And) e.and_imm(dst, imm);
                    else if (i.op == Op::Or) e.or_imm(dst, imm);
                    else e.xor_imm(dst, imm);
                } else {
                    const Reg rhs = load_to(i.right, Reg::RDX);
                    if (dst == rhs) {
                        load_into(i.left, Reg::RAX);
                        if (i.op == Op::And) e.and_(Reg::RAX, rhs);
                        else if (i.op == Op::Or) e.or_(Reg::RAX, rhs);
                        else e.xor_(Reg::RAX, rhs);
                        store_from(i.dst, Reg::RAX);
                        return true;
                    }
                    load_into(i.left, dst);
                    if (i.op == Op::And) e.and_(dst, rhs);
                    else if (i.op == Op::Or) e.or_(dst, rhs);
                    else e.xor_(dst, rhs);
                }
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::Shr: {
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                if (i.right >= constant_base) {
                    const auto s = constants[i.right - constant_base];
                    if (s < 0 || s >= 64) { e.jmp(deopt_label); return true; }
                    load_into(i.left, dst);
                    if (s > 0) e.sar_imm(dst, static_cast<std::uint8_t>(s));
                } else {
                    load_into(i.right, Reg::RCX);
                    const auto sb = bounds(i.right, pc);
                    if (sb.low < 0 || sb.high >= 64) {
                        e.cmp_imm(Reg::RCX, 64);
                        e.jcc(CC::AE, deopt_label);
                    }
                    load_into(i.left, dst);
                    e.sar_cl(dst);
                }
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::Shl: {
                load_into(i.left, Reg::RAX);
                e.mov(Reg::RDX, Reg::RAX); // save orig
                if (i.right >= constant_base) {
                    const auto s = constants[i.right - constant_base];
                    if (s < 0 || s >= 64) { e.jmp(deopt_label); return true; }
                    if (s > 0) {
                        e.shl_imm(Reg::RAX, static_cast<std::uint8_t>(s));
                        e.mov(Reg::RCX, Reg::RAX);
                        e.sar_imm(Reg::RCX, static_cast<std::uint8_t>(s));
                        e.cmp(Reg::RCX, Reg::RDX);
                        e.jcc(CC::NE, deopt_label);
                    }
                } else {
                    load_into(i.right, Reg::RCX);
                    const auto sb = bounds(i.right, pc);
                    if (sb.low < 0 || sb.high >= 64) {
                        e.cmp_imm(Reg::RCX, 64);
                        e.jcc(CC::AE, deopt_label);
                    }
                    e.shl_cl(Reg::RAX);
                    e.mov_store(Reg::RSP, 0, Reg::RAX); // save shifted
                    e.sar_cl(Reg::RAX);
                    e.cmp(Reg::RAX, Reg::RDX);
                    e.jcc(CC::NE, deopt_label);
                    e.mov_load(Reg::RAX, Reg::RSP, 0);
                }
                store_from(i.dst, Reg::RAX);
                return true;
            }
            case Op::Less: case Op::LessEqual: case Op::Greater:
            case Op::GreaterEqual: case Op::Equal: case Op::NotEqual: {
                const Reg lhs = load_to(i.left, Reg::RAX);
                if (i.right >= constant_base && x64::X64Emitter::fits_i32(constants[i.right - constant_base])) {
                    e.cmp_imm(lhs, static_cast<std::int32_t>(constants[i.right - constant_base]));
                } else {
                    const Reg rhs = load_to(i.right, Reg::RDX);
                    e.cmp(lhs, rhs);
                }
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                e.setcc_zext(cmp_cc(i.op), dst);
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::ListLen: {
                const auto hdr_off = static_cast<std::int32_t>(i.left * sizeof(HuaListI64Header));
                e.mov_load(Reg::RAX, kCtx, 32); // ctx->lists
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                e.mov_load(dst, Reg::RAX, hdr_off + 8); // len
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::ListGet: {
                const auto hdr_off = static_cast<std::int32_t>(i.left * sizeof(HuaListI64Header));
                e.mov_load(Reg::RAX, kCtx, 32); // ctx->lists
                const Reg idx = load_to(i.right, Reg::RCX);
                e.cmp_rm(idx, Reg::RAX, hdr_off + 8); // unsigned idx >= len (also catches idx < 0)
                e.jcc(CC::AE, deopt_label);
                e.mov_load(Reg::RDX, Reg::RAX, hdr_off + 0); // data
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                e.mov_load_sib(dst, Reg::RDX, idx, 3, 0); // data[idx]
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::ListSet: {
                const auto hdr_off = static_cast<std::int32_t>(i.left * sizeof(HuaListI64Header));
                e.mov_load(Reg::RAX, kCtx, 32); // ctx->lists
                const Reg idx = load_to(i.right, Reg::RCX);
                e.cmp_rm(idx, Reg::RAX, hdr_off + 8);
                e.jcc(CC::AE, deopt_label);
                e.mov_load(Reg::RDX, Reg::RAX, hdr_off + 0); // data
                if (i.extra >= constant_base) {
                    e.mov_store(Reg::RSP, 0, idx); // preserve idx if idx was in RCX
                    e.mov_imm(Reg::RAX, constants[i.extra - constant_base]);
                    const Reg idx2 = (idx == Reg::RCX) ? Reg::RCX : idx;
                    e.mov_store_sib(Reg::RDX, idx2, 3, 0, Reg::RAX);
                    e.mov_load(Reg::RAX, kCtx, 32);
                } else {
                    const Reg val = locs[i.extra].in_reg ? locs[i.extra].reg : (e.mov_load(Reg::RAX, Reg::RSP, locs[i.extra].spill_off), Reg::RAX);
                    e.mov_store_sib(Reg::RDX, idx, 3, 0, val);
                    if (val == Reg::RAX) e.mov_load(Reg::RAX, kCtx, 32);
                }
                e.inc_mem64(Reg::RAX, hdr_off + 24); // ++revision
                const Reg dst = locs[i.dst].in_reg ? locs[i.dst].reg : Reg::RAX;
                e.mov_imm(dst, 1);
                if (!locs[i.dst].in_reg) store_from(i.dst, dst);
                return true;
            }
            case Op::ListAppend: {
                const auto hdr_off = static_cast<std::int32_t>(i.left * sizeof(HuaListI64Header));
                e.mov_load(Reg::RAX, kCtx, 32); // ctx->lists
                e.mov_load(Reg::RCX, Reg::RAX, hdr_off + 8); // len
                e.cmp_rm(Reg::RCX, Reg::RAX, hdr_off + 16);  // len >= cap -> deopt
                e.jcc(CC::AE, deopt_label);
                e.mov_load(Reg::RDX, Reg::RAX, hdr_off + 0); // data
                if (i.right >= constant_base) {
                    e.mov_imm(Reg::RAX, constants[i.right - constant_base]);
                    e.mov_store_sib(Reg::RDX, Reg::RCX, 3, 0, Reg::RAX);
                    e.mov_load(Reg::RAX, kCtx, 32);
                } else if (locs[i.right].in_reg) {
                    e.mov_store_sib(Reg::RDX, Reg::RCX, 3, 0, locs[i.right].reg);
                } else {
                    e.mov_load(Reg::RAX, Reg::RSP, locs[i.right].spill_off);
                    e.mov_store_sib(Reg::RDX, Reg::RCX, 3, 0, Reg::RAX);
                    e.mov_load(Reg::RAX, kCtx, 32);
                }
                e.add_imm(Reg::RCX, 1);
                e.mov_store(Reg::RAX, hdr_off + 8, Reg::RCX); // len = len + 1
                e.inc_mem64(Reg::RAX, hdr_off + 24);          // ++revision
                store_from(i.dst, Reg::RCX);
                return true;
            }
            case Op::MapGetOrPrefixI: {
                e.mov_load(kArg0, kCtx, 40);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaMapHeader)));
                e.mov_load(kArg1, kCtx, 56);
                if (i.aux > 0) e.add_imm(kArg1, static_cast<std::int32_t>(i.aux * sizeof(HuaStr)));
                load_into(i.right, kArg2);
                load_into(i.extra, kArg3);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_map_get_or_prefix_i64));
                e.call_reg(Reg::RAX);
                store_from(i.dst, Reg::RAX);
                return true;
            }
            case Op::MapHasPrefixI: {
                e.mov_load(kArg0, kCtx, 40);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaMapHeader)));
                e.mov_load(kArg1, kCtx, 56);
                if (i.aux > 0) e.add_imm(kArg1, static_cast<std::int32_t>(i.aux * sizeof(HuaStr)));
                load_into(i.right, kArg2);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_map_has_prefix_i64));
                e.call_reg(Reg::RAX);
                store_from(i.dst, Reg::RAX);
                return true;
            }
            case Op::MapGetPrefixI: {
                e.mov_load(kArg0, kCtx, 40);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaMapHeader)));
                e.mov_load(kArg1, kCtx, 56);
                if (i.aux > 0) e.add_imm(kArg1, static_cast<std::int32_t>(i.aux * sizeof(HuaStr)));
                load_into(i.right, kArg2);
                e.lea(kArg3, Reg::RSP, scratch_out_off);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_map_get_prefix_i64));
                e.call_reg(Reg::RAX);
                e.test(Reg::RAX, Reg::RAX);
                e.jcc(CC::E, deopt_label);
                e.mov_load(Reg::RAX, Reg::RSP, scratch_out_off);
                store_from(i.dst, Reg::RAX);
                return true;
            }
            case Op::MapGetOrI: {
                e.mov_load(kArg0, kCtx, 40);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaMapHeader)));
                load_into(i.right, kArg1);
                load_into(i.extra, kArg2);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_map_get_or_i64));
                e.call_reg(Reg::RAX);
                store_from(i.dst, Reg::RAX);
                return true;
            }
            case Op::MapHasI: {
                e.mov_load(kArg0, kCtx, 40);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaMapHeader)));
                load_into(i.right, kArg1);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_map_has_i64));
                e.call_reg(Reg::RAX);
                store_from(i.dst, Reg::RAX);
                return true;
            }
            case Op::MapGetI: {
                e.mov_load(kArg0, kCtx, 40);
                if (i.left > 0) e.add_imm(kArg0, static_cast<std::int32_t>(i.left * sizeof(HuaMapHeader)));
                load_into(i.right, kArg1);
                e.lea(kArg2, Reg::RSP, scratch_out_off);
                e.mov_imm(Reg::RAX, reinterpret_cast<std::int64_t>(&hua_rt_map_get_i64));
                e.call_reg(Reg::RAX);
                e.test(Reg::RAX, Reg::RAX);
                e.jcc(CC::E, deopt_label);
                e.mov_load(Reg::RAX, Reg::RSP, scratch_out_off);
                store_from(i.dst, Reg::RAX);
                return true;
            }
            default:
                return false;
            }
        }
    };
#endif

    NativeEntry entry_{};
    std::optional<TripBound> trip_;
    std::size_t orig_scalar_count_{};
    std::size_t param_count_{};
    std::vector<PlainInput> plain_inputs_;
    std::vector<ListInput> list_inputs_;
    std::vector<MapInput> map_inputs_;
    std::vector<BufInput> buf_inputs_;
    std::optional<BufferBatch> buffer_batch_;
    std::vector<StrInput> str_inputs_;
    std::vector<RangeGuard> range_guards_;
    unsigned min_call_headroom_{};
    bool return_mode_{true};
    bool has_side_effects_{false};
    std::vector<std::int64_t> regs_buf_;
    std::vector<HuaListI64Header> list_headers_;
    std::vector<HuaMapHeader> map_headers_;
    std::vector<HuaBufHeader> buf_headers_;
    std::vector<HuaStr> str_views_;
};

} // namespace hua::register_native
