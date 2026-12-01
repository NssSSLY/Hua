#pragma once

#include "hua/vm.hpp"
#include <wasmtime.h>
#include <algorithm>
#include <bit>
#include <cstdint>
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
    Jump, JumpFalse, JumpTrue, Return, Unknown
};

struct Instruction {
    Op op;
    unsigned dst, left, right;
    std::size_t target;
    unsigned weight{1};
};

struct PlainInput {
    unsigned value_reg;
    const PlainRecordLayout* layout;
    unsigned field_count;
    unsigned dst_scalar_base;
};

struct RangeGuard {
    unsigned step_reg;
    unsigned done_reg;
};

inline bool branch(Op op) { return op == Op::Jump || op == Op::JumpFalse || op == Op::JumpTrue; }

class ScalarLoop {
public:
    struct Result { std::int64_t value; std::uint64_t steps; };

    static std::unique_ptr<ScalarLoop> compile(std::span<const Instruction> code,
                                               std::span<const std::int64_t> constants,
                                               std::size_t constant_base,
                                               std::size_t orig_scalar_count,
                                               std::size_t param_count,
                                               std::vector<PlainInput> plain_inputs,
                                               std::vector<RangeGuard> range_guards,
                                               unsigned min_call_headroom,
                                               std::size_t header, std::size_t back_edge) {
        if (code.size() > 512 || constant_base > 64 || param_count > constant_base ||
            orig_scalar_count > param_count || back_edge + 1 >= code.size()) return {};
        if (header >= back_edge || code[back_edge].op != Op::Jump || code[back_edge].target != header) return {};
        const auto exit = back_edge + 1;
        for (std::size_t pc = header; pc < code.size(); ++pc) {
            if (!branch(code[pc].op) || pc == back_edge) continue;
            const auto target = code[pc].target;
            if (target <= pc || target >= code.size() || (pc < exit && target > exit)) return {};
        }
        if (code.back().op != Op::Return) return {};

        const auto trip = trip_bound(code, constants, constant_base, header, back_edge);
        Emitter emitter{code, constants, constant_base, ranges(code, constants, constant_base, header, trip), {}};
        // WebAssembly local declarations precede all instructions.
        emitter.wat = "(module (func (export \"resume\") (param $limit i64)";
        for (std::size_t reg = 0; reg < param_count; ++reg) emitter.wat += "(param " + name(reg) + " i64)";
        const bool uniform = trip && trip->iteration_steps != 0;
        emitter.wat += "(result i64 i64) (local $steps i64) (local $result i64)";
        for (std::size_t reg = param_count; reg < constant_base; ++reg) emitter.wat += "(local " + name(reg) + " i64)";
        if (uniform) emitter.wat += "(local $start i64)(local.set $start " + emitter.read(trip->counter) + ')';
        if (uniform && back_edge - header <= 64) {
            const auto index = emitter.read(trip->counter);
            const auto limit_expr = trip->limit_const ? literal(*trip->limit_const) : emitter.read(trip->limit_reg);
            const auto limit_m2 = trip->limit_const
                ? literal(*trip->limit_const - 2)
                : binary("i64.sub", limit_expr, literal(2));
            emitter.wat += "(block $done (loop $pair (br_if $done " +
                binary("i64.gt_s", index, limit_m2) + ')';
            if (!emitter.region(header + 2, back_edge, back_edge, false) ||
                !emitter.region(header + 2, back_edge, back_edge, false)) return {};
            emitter.wat += "(br $pair)))(if " + binary("i64.lt_s", index, limit_expr) + " (then ";
            if (!emitter.region(header + 2, back_edge, back_edge, false)) return {};
            emitter.wat += "))";
        } else {
            emitter.wat += "(block " + label(exit) + " (loop " + label(header);
            if (!trip) emitter.reject_if("(i64.gt_u (local.get $steps) (local.get $limit))");
            if (!emitter.region(header, exit, back_edge, !uniform)) return {};
            emitter.wat += "))";
        }
        if (uniform) {
            const auto iterations = binary("i64.sub", emitter.read(trip->counter), "(local.get $start)");
            emitter.wat += "(local.set $steps (i64.add " + literal(trip->exit_steps) + ' ' +
                binary("i64.mul", iterations, literal(trip->iteration_steps)) + "))";
        }
        if (!emitter.region(exit, code.size(), back_edge, true)) return {};
        emitter.wat += "unreachable))";

        auto* compiler = engine();
        if (!compiler) return {};
        wasm_byte_vec_t bytes{};
        if (auto* error = wasmtime_wat2wasm(emitter.wat.data(), emitter.wat.size(), &bytes)) {
            wasmtime_error_delete(error);
            return {};
        }
        wasmtime_module_t* raw_module{};
        auto* error = wasmtime_module_new(compiler, reinterpret_cast<const std::uint8_t*>(bytes.data), bytes.size, &raw_module);
        wasm_byte_vec_delete(&bytes);
        if (error) { wasmtime_error_delete(error); return {}; }
        const Module module(raw_module, wasmtime_module_delete);

        auto loop = std::unique_ptr<ScalarLoop>(new ScalarLoop);
        loop->store_.reset(wasmtime_store_new(compiler, nullptr, nullptr));
        if (!loop->store_) return {};
        auto* context = wasmtime_store_context(loop->store_.get());
        wasmtime_instance_t instance{};
        wasm_trap_t* trap{};
        error = wasmtime_instance_new(context, module.get(), nullptr, 0, &instance, &trap);
        if (error) wasmtime_error_delete(error);
        if (trap) wasm_trap_delete(trap);
        if (error || trap) return {};
        wasmtime_extern_t exported{};
        if (!wasmtime_instance_export_get(context, &instance, "resume", 6, &exported) || exported.kind != WASMTIME_EXTERN_FUNC)
            return {};
        loop->function_ = exported.of.func;
        loop->trip_ = trip;
        loop->orig_scalar_count_ = orig_scalar_count;
        loop->plain_inputs_ = std::move(plain_inputs);
        loop->range_guards_ = std::move(range_guards);
        loop->min_call_headroom_ = min_call_headroom;
        loop->arguments_.resize(1 + param_count);
        for (auto& argument : loop->arguments_) argument.kind = WASMTIME_I64;
        return loop;
    }

    std::optional<Result> resume(const RegisterValue* registers, const Value* values,
                                 std::uint64_t remaining, std::size_t call_headroom) {
        constexpr auto limit = std::numeric_limits<std::int64_t>::max() - 512;
        if (remaining == 0 || call_headroom < min_call_headroom_) return {};
        for (const auto& g : range_guards_) {
            if (registers[g.step_reg].i != 1 || registers[g.done_reg].i != 0) return {};
        }
        if (trip_) {
            const auto start = registers[trip_->counter].i;
            const auto limit_val = trip_->limit_const ? *trip_->limit_const : registers[trip_->limit_reg].i;
            if (start < 0 || limit_val <= 0) return {};
            if (!trip_->limit_const && limit_val > (1LL << 30)) return {};
            const auto visits = start < limit_val ? static_cast<std::uint64_t>(limit_val - start) : 0;
            if (remaining / trip_->max_steps <= visits) return {};
        }
        arguments_[0].of.i64 = static_cast<std::int64_t>(std::min(remaining, static_cast<std::uint64_t>(limit)));
        for (std::size_t i = 0; i < orig_scalar_count_; ++i)
            arguments_[1 + i].of.i64 = std::bit_cast<std::int64_t>(registers[i]);
        for (const auto& in : plain_inputs_) {
            const auto* p = cget_if<PlainRecord>(&values[in.value_reg].data);
            if (!p || p->layout.get() != in.layout) return {};
            for (unsigned f = 0; f < in.field_count; ++f)
                arguments_[1 + in.dst_scalar_base + f].of.i64 = static_cast<std::int64_t>(p->cells[f]);
        }
        wasmtime_val_t result[2]{};
        wasm_trap_t* trap{};
        auto* error = wasmtime_func_call(wasmtime_store_context(store_.get()), &function_,
                                         arguments_.data(), arguments_.size(), result, 2, &trap);
        if (error) wasmtime_error_delete(error);
        if (trap) wasm_trap_delete(trap);
        if (error || trap || result[1].of.i64 <= 0 || static_cast<std::uint64_t>(result[1].of.i64) > remaining) return {};
        return Result{result[0].of.i64, static_cast<std::uint64_t>(result[1].of.i64)};
    }

    unsigned min_call_headroom() const { return min_call_headroom_; }

private:
    struct TripBound {
        unsigned counter;
        unsigned limit_reg;
        std::optional<std::int64_t> limit_const;
        std::size_t max_steps;
        unsigned iteration_steps;
        unsigned exit_steps;
    };

    static unsigned uniform_steps(std::span<const Instruction> code, std::size_t header, std::size_t back_edge) {
        // Compute costs to the back edge. A second exit or unequal branch
        // costs requires the general block counter.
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

    using Module = std::unique_ptr<wasmtime_module_t, decltype(&wasmtime_module_delete)>;
    std::unique_ptr<wasmtime_store_t, decltype(&wasmtime_store_delete)> store_{nullptr, wasmtime_store_delete};
    wasmtime_func_t function_{};
    std::vector<wasmtime_val_t> arguments_;
    std::optional<TripBound> trip_;
    std::size_t orig_scalar_count_{};
    std::vector<PlainInput> plain_inputs_;
    std::vector<RangeGuard> range_guards_;
    unsigned min_call_headroom_{};

    static wasm_engine_t* engine() {
        static const std::unique_ptr<wasm_engine_t, decltype(&wasm_engine_delete)> compiler{
            wasm_engine_new(), wasm_engine_delete};
        return compiler.get();
    }

    static std::string name(std::size_t reg) { return "$r" + std::to_string(reg); }
    static std::string label(std::size_t pc) { return "$p" + std::to_string(pc); }
    static std::string literal(std::int64_t n) { return "(i64.const " + std::to_string(n) + ')'; }
    static std::string binary(std::string_view op, const std::string& left, const std::string& right) {
        return '(' + std::string(op) + ' ' + left + ' ' + right + ')';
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
        case Op::Less: case Op::LessEqual: case Op::Greater: case Op::GreaterEqual:
        case Op::Equal: case Op::NotEqual: return {0, 1};
        default: break;
        }
        return {};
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
                    else if (i.op == Op::Neg || i.op == Op::Not) state[i.dst] = integer_range(i.op, read(state, i.left), {});
                    else state[i.dst] = integer_range(i.op, read(state, i.left), read(state, i.right));
                }
                merge(pc + 1, state);
            }
        }
        return facts;
    }

    struct Emitter {
        std::span<const Instruction> code;
        std::span<const std::int64_t> constants;
        std::size_t constant_base;
        Facts facts;
        std::string wat;

        std::string read(unsigned reg) const {
            return reg < constant_base ? "(local.get " + name(reg) + ')' : literal(constants[reg - constant_base]);
        }
        void write(unsigned dst, const std::string& expression) { wat += "(local.set " + name(dst) + ' ' + expression + ')'; }
        void reject_if(const std::string& condition) { wat += "(if " + condition + " (then unreachable))"; }

        bool region(std::size_t first, std::size_t end, std::size_t back_edge, bool charge) {
            std::vector<bool> targets(end - first), boundaries(end - first);
            boundaries[0] = true;
            for (std::size_t pc = first; pc < end; ++pc) {
                const auto& i = code[pc];
                if (branch(i.op) && i.target > pc && i.target < end)
                    targets[i.target - first] = boundaries[i.target - first] = true;
                if ((branch(i.op) || i.op == Op::Return) && pc + 1 < end) boundaries[pc + 1 - first] = true;
            }
            for (std::size_t pc = end; pc-- > first;) {
                if (targets[pc - first]) wat += "(block " + label(pc);
            }
            for (std::size_t pc = first; pc < end; ++pc) {
                if (targets[pc - first]) wat += ')';
                if (charge && boundaries[pc - first]) {
                    const auto next = std::find(boundaries.begin() + (pc - first + 1), boundaries.end(), true);
                    const std::size_t next_pc = first + static_cast<std::size_t>(next - boundaries.begin());
                    std::int64_t block_weight = 0;
                    for (std::size_t k = pc; k < next_pc; ++k) block_weight += code[k].weight;
                    if (block_weight > 0)
                        wat += "(local.set $steps (i64.add (local.get $steps) " + literal(block_weight) + "))";
                }
                if (pc == back_edge) wat += "(br " + label(code[pc].target) + ')';
                else if (charge || !select_diamond(pc, end)) {
                    if (!instruction(code[pc], pc)) return false;
                }
            }
            return true;
        }

        std::uint64_t live_after(std::size_t join) const {
            std::vector<std::uint64_t> live(code.size());
            const auto bit = [&](unsigned reg) { return reg < constant_base ? (std::uint64_t{1} << reg) : 0ull; };
            bool changed = true;
            while (changed) {
                changed = false;
                for (auto pc = code.size(); pc-- > 0;) {
                    const auto& i = code[pc];
                    const auto next = pc + 1 < code.size() ? live[pc + 1] : 0ull;
                    auto before = next;
                    if (i.op == Op::Unknown) before = std::numeric_limits<std::uint64_t>::max();
                    else if (i.op == Op::Nop) before = next;
                    else if (i.op == Op::Return) before = bit(i.dst);
                    else if (branch(i.op)) {
                        if (i.target >= code.size()) return std::numeric_limits<std::uint64_t>::max();
                        before = live[i.target];
                        if (i.op != Op::Jump) before |= next | bit(i.dst);
                    } else {
                        const bool unary = i.op == Op::Move || i.op == Op::Neg || i.op == Op::Not;
                        before = (next & ~bit(i.dst)) | bit(i.left) | (unary ? 0ull : bit(i.right));
                    }
                    if (before != live[pc]) { live[pc] = before; changed = true; }
                }
            }
            return live[join];
        }

        bool select_diamond(std::size_t pc, std::size_t end) {
            const auto& test = code[pc];
            const auto other = test.target;
            if (test.op != Op::JumpFalse || other <= pc + 2 || other >= end || !facts[pc]) return false;
            const auto& skip = code[other - 1];
            const auto join = skip.target;
            if (skip.op != Op::Jump || join <= other || join >= end || join - pc > 12) return false;
            std::uint64_t changed = 0;
            for (std::size_t k = pc + 1; k < join; ++k) {
                if (k == other - 1) continue;
                const auto& i = code[k];
                if (i.op == Op::Nop) continue;
                if (branch(i.op) || i.op == Op::Return || i.dst >= constant_base) return false;
                changed |= std::uint64_t{1} << i.dst;
            }
            const auto outputs = changed & live_after(join);
            if (!std::has_single_bit(outputs)) return false;
            const auto dst = static_cast<unsigned>(std::countr_zero(outputs));
            const auto expression = [&](std::size_t first, std::size_t last) -> std::optional<std::string> {
                auto state = *facts[pc];
                std::vector<std::string> strings(constant_base);
                const auto value = [&](unsigned reg) { return reg < constant_base && !strings[reg].empty() ? strings[reg] : read(reg); };
                const auto range = [&](unsigned reg) { return reg < constant_base ? state[reg] : bounds(reg, pc); };
                for (auto at = first; at < last; ++at) {
                    const auto& i = code[at];
                    if (i.op == Op::Nop) continue;
                    const auto l = range(i.left);
                    const auto r = i.op == Op::Move ? Range{} : range(i.right);
                    const auto result = i.op == Op::Move ? l : integer_range(i.op, l, r);
                    const auto left = value(i.left);
                    const auto right = i.op == Op::Move ? std::string{} : value(i.right);
                    switch (i.op) {
                    case Op::Move: strings[i.dst] = left; break;
                    case Op::Add: case Op::Subtract:
                        if (result == Range{}) return {};
                        strings[i.dst] = binary(i.op == Op::Add ? "i64.add" : "i64.sub", left, right);
                        break;
                    case Op::And: strings[i.dst] = binary("i64.and", left, right); break;
                    case Op::Divide: case Op::Remainder:
                        if (l.low < 0 || r.low != r.high || r.low <= 0) return {};
                        strings[i.dst] = unsigned_division(i.op, left, right, l, r.low);
                        break;
                    default: return {};
                    }
                    state[i.dst] = result;
                }
                return value(dst);
            };
            const auto yes = expression(pc + 1, other - 1);
            const auto no = expression(other, join);
            if (!yes || !no) return false;
            write(dst, "(select " + *no + ' ' + *yes + " (i64.eqz " + read(test.dst) + "))");
            wat += "(br " + label(join) + ')';
            return true;
        }

        static std::string unsigned_division(Op op, const std::string& left, const std::string& right,
                                             Range dividend, std::int64_t divisor) {
            constexpr auto u32_max = std::numeric_limits<std::uint32_t>::max();
            if (dividend.high <= u32_max && divisor <= u32_max) {
                const auto left32 = "(i32.wrap_i64 " + left + ')';
                const auto right32 = "(i32.wrap_i64 " + right + ')';
                return "(i64.extend_i32_u " + binary(op == Op::Divide ? "i32.div_u" : "i32.rem_u", left32, right32) + ')';
            }
            return binary(op == Op::Divide ? "i64.div_u" : "i64.rem_u", left, right);
        }

        Range bounds(unsigned reg, std::size_t pc) const {
            if (reg >= constant_base) return {constants[reg - constant_base], constants[reg - constant_base]};
            return facts[pc] ? (*facts[pc])[reg] : Range{};
        }

        bool instruction(const Instruction& i, std::size_t pc) {
            if (i.op == Op::Nop) return true;
            if (i.op == Op::Jump) { wat += "(br " + label(i.target) + ')'; return true; }
            if (i.op == Op::JumpFalse || i.op == Op::JumpTrue) {
                const auto test = "(i64.eqz " + read(i.dst) + ')';
                wat += "(br_if " + label(i.target) + ' ' + (i.op == Op::JumpFalse ? test : "(i32.eqz " + test + ')') + ')';
                return true;
            }
            if (i.op == Op::Return) { wat += "(return " + read(i.dst) + " (local.get $steps))"; return true; }
            if (i.dst >= constant_base) return false;
            const auto left = read(i.left);
            if (i.op == Op::Move) { write(i.dst, left); return true; }
            if (i.op == Op::Not) { write(i.dst, "(i64.extend_i32_u (i64.eqz " + left + "))"); return true; }
            if (i.op == Op::Neg) {
                if (bounds(i.left, pc).low == Range::min)
                    reject_if(binary("i64.eq", left, literal(Range::min)));
                write(i.dst, binary("i64.sub", literal(0), left));
                return true;
            }
            const auto right = read(i.right);
            switch (i.op) {
            case Op::Add:
            case Op::Subtract: {
                const bool add = i.op == Op::Add;
                const auto calculation = binary(add ? "i64.add" : "i64.sub", left, right);
                if (integer_range(i.op, bounds(i.left, pc), bounds(i.right, pc)) != Range{}) {
                    write(i.dst, calculation);
                    return true;
                }
                wat += "(local.set $result " + calculation + ')';
                const std::string result = "(local.get $result)";
                const auto overflow = binary("i64.and", binary("i64.xor", left, add ? result : right),
                                             binary("i64.xor", add ? right : left, result));
                reject_if(binary("i64.lt_s", overflow, literal(0)));
                write(i.dst, result);
                return true;
            }
            case Op::Multiply: {
                if (integer_range(i.op, bounds(i.left, pc), bounds(i.right, pc)) != Range{}) {
                    write(i.dst, binary("i64.mul", left, right));
                    return true;
                }
                const bool right_constant = i.right >= constant_base;
                const bool left_constant = i.left >= constant_base;
                if (right_constant || left_constant) {
                    const auto factor = constants[(right_constant ? i.right : i.left) - constant_base];
                    if (factor > 0) {
                        const auto& varying = right_constant ? left : right;
                        if (factor != 1) {
                            reject_if(binary("i32.or",
                                binary("i64.lt_s", varying, literal(std::numeric_limits<std::int64_t>::min() / factor)),
                                binary("i64.gt_s", varying, literal(std::numeric_limits<std::int64_t>::max() / factor))));
                        }
                        write(i.dst, binary("i64.mul", left, right));
                        return true;
                    }
                }
                wat += "(local.set $result " + binary("i64.mul", left, right) + ')';
                const std::string result = "(local.get $result)";
                const auto non_zero = binary("i64.ne", left, literal(0));
                const auto min_neg1 = binary("i32.and", binary("i64.eq", left, literal(-1)), binary("i64.eq", right, literal(Range::min)));
                wat += "(if " + non_zero + " (then (if " + min_neg1 + " (then unreachable) (else (if " +
                    binary("i64.ne", binary("i64.div_s", result, left), right) + " (then unreachable))))))";
                write(i.dst, result);
                return true;
            }
            case Op::Divide:
            case Op::Remainder: {
                if (i.right < constant_base || constants[i.right - constant_base] <= 0) return false;
                const auto dividend = bounds(i.left, pc);
                if (dividend.low >= 0) {
                    write(i.dst, unsigned_division(i.op, left, right, dividend, constants[i.right - constant_base]));
                    return true;
                }
                const auto remainder = binary("i64.rem_s", left, right);
                wat += "(local.set $result " + remainder + ')';
                const std::string rem = "(local.get $result)";
                const auto negative = binary("i64.lt_s", rem, literal(0));
                if (i.op == Op::Divide) {
                    write(i.dst, binary("i64.sub", binary("i64.div_s", left, right), "(i64.extend_i32_u " + negative + ')'));
                } else {
                    write(i.dst, "(select " + binary("i64.add", rem, right) + ' ' + rem + ' ' + negative + ')');
                }
                return true;
            }
            case Op::And: write(i.dst, binary("i64.and", left, right)); return true;
            case Op::Or: write(i.dst, binary("i64.or", left, right)); return true;
            case Op::Xor: write(i.dst, binary("i64.xor", left, right)); return true;
            case Op::Shr: {
                const auto sb = bounds(i.right, pc);
                if (sb.low < 0 || sb.high >= 64)
                    reject_if(binary("i64.ge_u", right, literal(64)));
                write(i.dst, binary("i64.shr_s", left, right));
                return true;
            }
            case Op::Shl: {
                const auto sb = bounds(i.right, pc);
                if (sb.low < 0 || sb.high >= 64)
                    reject_if(binary("i64.ge_u", right, literal(64)));
                wat += "(local.set $result " + binary("i64.shl", left, right) + ')';
                const std::string result = "(local.get $result)";
                reject_if(binary("i64.ne", binary("i64.shr_s", result, right), left));
                write(i.dst, result);
                return true;
            }
            case Op::Less: case Op::LessEqual: case Op::Greater: case Op::GreaterEqual: case Op::Equal: case Op::NotEqual: {
                const auto predicate = i.op == Op::Less ? "i64.lt_s" : i.op == Op::LessEqual ? "i64.le_s" :
                    i.op == Op::Greater ? "i64.gt_s" : i.op == Op::GreaterEqual ? "i64.ge_s" : i.op == Op::Equal ? "i64.eq" : "i64.ne";
                write(i.dst, "(i64.extend_i32_u " + binary(predicate, left, right) + ')');
                return true;
            }
            default: return false;
            }
        }
    };
};

}
