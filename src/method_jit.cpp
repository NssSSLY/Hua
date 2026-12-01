#include "hua/method_jit.hpp"
#include "x64_emitter.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace hua {

namespace {
using namespace hua::x64;

constexpr std::int32_t kCtxArgs       = static_cast<std::int32_t>(offsetof(MethodVmCtx, args));
constexpr std::int32_t kCtxStepLimit  = static_cast<std::int32_t>(offsetof(MethodVmCtx, step_limit));
constexpr std::int32_t kCtxStepsUsed  = static_cast<std::int32_t>(offsetof(MethodVmCtx, steps_used));
constexpr std::int32_t kCtxResultOut  = static_cast<std::int32_t>(offsetof(MethodVmCtx, result_out));
constexpr std::int32_t kCtxCallDepth  = static_cast<std::int32_t>(offsetof(MethodVmCtx, call_depth));
constexpr std::int32_t kCtxCallLimit  = static_cast<std::int32_t>(offsetof(MethodVmCtx, call_limit));
constexpr std::int32_t kCtxPeakCalls  = static_cast<std::int32_t>(offsetof(MethodVmCtx, peak_calls));
constexpr std::int32_t kCtxTrapCode   = static_cast<std::int32_t>(offsetof(MethodVmCtx, trap_code));
constexpr std::int32_t kCtxTrapPc     = static_cast<std::int32_t>(offsetof(MethodVmCtx, trap_pc));
constexpr std::int32_t kCtxTraceLen   = static_cast<std::int32_t>(offsetof(MethodVmCtx, trace_len));
constexpr std::int32_t kCtxTraceCap   = static_cast<std::int32_t>(offsetof(MethodVmCtx, trace_cap));
constexpr std::int32_t kCtxTracePcs   = static_cast<std::int32_t>(offsetof(MethodVmCtx, trace_pcs));
constexpr std::int32_t kCtxOutput     = static_cast<std::int32_t>(offsetof(MethodVmCtx, output));

constexpr std::uint32_t kTrapOverflow      = 1;
constexpr std::uint32_t kTrapDivZero       = 2;
constexpr std::uint32_t kTrapBudget        = 3;
constexpr std::uint32_t kTrapCallDepth     = 4;
constexpr std::uint32_t kTrapShiftRange    = 5;
constexpr std::uint32_t kTrapShiftOverflow = 6;
constexpr std::uint32_t kTrapRangeZero     = 7;

// Internal Hua native calling convention: R15 = MethodVmCtx*, R14 = steps_used,
// args in RCX, RDX, R8, R9, R10, R11 (max 6 args).
constexpr Reg kArgRegs[6] = {Reg::RCX, Reg::RDX, Reg::R8, Reg::R9, Reg::R10, Reg::R11};

#if defined(_WIN32)
constexpr Reg kCArg0 = Reg::RCX;
constexpr Reg kCArg1 = Reg::RDX;
constexpr Reg kCArg2 = Reg::R8;
#else
constexpr Reg kCArg0 = Reg::RDI;
constexpr Reg kCArg1 = Reg::RSI;
constexpr Reg kCArg2 = Reg::RDX;
#endif

std::uintptr_t symbol_resolver_thunk(std::uint32_t id, const std::uint8_t* rodata_base) {
    return resolve_runtime_symbol(static_cast<RuntimeSymbolId>(id), rodata_base);
}

std::int32_t slot_disp(std::uint16_t reg) {
    return -static_cast<std::int32_t>(reg + 1) * 8;
}

void load_val(X64Emitter& e, const MethodFnIR& fn, Reg dst, std::uint16_t reg) {
    if (reg >= fn.local_count) {
        const std::size_t cidx = static_cast<std::size_t>(reg - fn.local_count);
        e.mov_imm(dst, fn.constants[cidx]);
    } else {
        e.mov_load(dst, Reg::RBP, slot_disp(reg));
    }
}

void store_val(X64Emitter& e, std::uint16_t reg, Reg src) {
    e.mov_store(Reg::RBP, slot_disp(reg), src);
}

struct TrapSite {
    Label label;
    std::uint32_t code{};
    std::uint32_t pc_offset{};
};

struct UnwindSite {
    Label label;
    std::uint32_t call_pc{};
};

bool emit_function(X64Emitter& e, const MethodFnIR& fn,
                   const std::vector<Label*>& fn_labels,
                   const std::vector<std::pair<std::uint32_t, std::uint32_t>>& rodata_str_spans) {
    if (fn.param_count > 6 || fn.local_count > 256 || fn.code.empty()) return false;

    const std::size_t n = fn.code.size();
    std::vector<Label> pc_labels(n + 1);
    std::vector<bool> is_bb_start(n, false);
    is_bb_start[0] = true;

    for (std::size_t pc = 0; pc < n; ++pc) {
        const auto& ins = fn.code[pc];
        if (ins.op == MethodOp::Jump || ins.op == MethodOp::JumpFalse ||
            ins.op == MethodOp::JumpTrue || ins.op == MethodOp::IterNext) {
            if (ins.target > n) return false;
            if (ins.target < n) is_bb_start[ins.target] = true;
            if (pc + 1 < n) is_bb_start[pc + 1] = true;
        } else if (ins.op == MethodOp::Call || ins.op == MethodOp::Return ||
                   ins.op == MethodOp::ReturnVoid || ins.op == MethodOp::PrintI64 ||
                   ins.op == MethodOp::PrintBool || ins.op == MethodOp::PrintStr ||
                   ins.op == MethodOp::MonotonicNs) {
            if (pc + 1 < n) is_bb_start[pc + 1] = true;
        }
    }

    // Prologue
    e.push(Reg::RBP);
    e.mov(Reg::RBP, Reg::RSP);
    const std::int32_t raw_frame = static_cast<std::int32_t>(fn.local_count) * 8 + 32;
    const std::int32_t frame_size = (raw_frame + 15) & ~15;
    e.sub_imm(Reg::RSP, frame_size);

    for (std::uint16_t p = 0; p < fn.param_count; ++p) {
        store_val(e, p, kArgRegs[p]);
    }

    Label epilogue;
    std::vector<TrapSite> traps;
    std::vector<UnwindSite> unwinds;

    auto add_trap = [&](std::uint32_t code, std::uint32_t pc_off) -> Label& {
        traps.push_back({Label{}, code, pc_off});
        return traps.back().label;
    };

    for (std::size_t pc = 0; pc < n; ++pc) {
        const auto& ins = fn.code[pc];
        e.bind(pc_labels[pc]);
        e.record_pcln(ins.file_id, ins.line, ins.col, fn.name_id, ins.start_offset, ins.end_offset);
        const auto ins_pc_off = static_cast<std::uint32_t>(e.buf.size());

        // Basic-block step accounting: exact match to register_vm.cpp per executed instruction.
        if (is_bb_start[pc]) {
            std::int32_t bb_len = 1;
            while (pc + static_cast<std::size_t>(bb_len) < n && !is_bb_start[pc + static_cast<std::size_t>(bb_len)]) {
                ++bb_len;
            }
            e.add_imm(Reg::R14, bb_len);
            e.cmp_rm(Reg::R14, Reg::R15, kCtxStepLimit);
            e.jcc(CC::A, add_trap(kTrapBudget, ins_pc_off));
        }

        switch (ins.op) {
        case MethodOp::Nop:
            break;
        case MethodOp::Mov:
            load_val(e, fn, Reg::RAX, ins.b);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::NegI:
            load_val(e, fn, Reg::RAX, ins.b);
            e.neg(Reg::RAX);
            e.jcc(CC::O, add_trap(kTrapOverflow, ins_pc_off));
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::NotB:
            load_val(e, fn, Reg::RAX, ins.b);
            e.test(Reg::RAX, Reg::RAX);
            e.setcc_zext(CC::E, Reg::RAX);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::AddI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.add(Reg::RAX, Reg::RCX);
            e.jcc(CC::O, add_trap(kTrapOverflow, ins_pc_off));
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::SubI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.sub(Reg::RAX, Reg::RCX);
            e.jcc(CC::O, add_trap(kTrapOverflow, ins_pc_off));
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::MulI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.imul(Reg::RAX, Reg::RCX);
            e.jcc(CC::O, add_trap(kTrapOverflow, ins_pc_off));
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::FloorDivI:
        case MethodOp::ModI: {
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.test(Reg::RCX, Reg::RCX);
            e.jcc(CC::E, add_trap(kTrapDivZero, ins_pc_off));
            // Check INT64_MIN / -1 overflow
            Label not_min_div;
            e.cmp_imm(Reg::RCX, -1);
            e.jcc(CC::NE, not_min_div);
            e.mov_imm(Reg::R8, std::numeric_limits<std::int64_t>::min());
            e.cmp(Reg::RAX, Reg::R8);
            e.jcc(CC::E, add_trap(kTrapOverflow, ins_pc_off));
            e.bind(not_min_div);
            e.cqo();
            e.idiv(Reg::RCX); // RAX = q, RDX = rem
            // Floor adjustment: if (rem != 0 && ((rem < 0) != (y < 0))) { --q; rem += y; }
            Label done_div;
            e.test(Reg::RDX, Reg::RDX);
            e.jcc(CC::E, done_div);
            e.mov(Reg::R8, Reg::RDX);
            e.xor_(Reg::R8, Reg::RCX);
            e.jcc(CC::NS, done_div);
            if (ins.op == MethodOp::FloorDivI) {
                e.sub_imm(Reg::RAX, 1);
            } else {
                e.add(Reg::RDX, Reg::RCX);
            }
            e.bind(done_div);
            store_val(e, ins.a, ins.op == MethodOp::FloorDivI ? Reg::RAX : Reg::RDX);
            break;
        }
        case MethodOp::BitAndI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.and_(Reg::RAX, Reg::RCX);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::BitOrI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.or_(Reg::RAX, Reg::RCX);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::BitXorI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.xor_(Reg::RAX, Reg::RCX);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::ShlI: {
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.cmp_imm(Reg::RCX, 64);
            e.jcc(CC::AE, add_trap(kTrapShiftRange, ins_pc_off));
            e.mov(Reg::RDX, Reg::RAX);
            e.shl_cl(Reg::RAX);
            e.mov(Reg::R8, Reg::RAX);
            e.sar_cl(Reg::R8);
            e.cmp(Reg::R8, Reg::RDX);
            e.jcc(CC::NE, add_trap(kTrapShiftOverflow, ins_pc_off));
            store_val(e, ins.a, Reg::RAX);
            break;
        }
        case MethodOp::ShrI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.cmp_imm(Reg::RCX, 64);
            e.jcc(CC::AE, add_trap(kTrapShiftRange, ins_pc_off));
            e.sar_cl(Reg::RAX);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::LtI:
        case MethodOp::LeI:
        case MethodOp::GtI:
        case MethodOp::GeI:
        case MethodOp::EqI:
        case MethodOp::NeI: {
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.cmp(Reg::RAX, Reg::RCX);
            CC cc = CC::E;
            switch (ins.op) {
            case MethodOp::LtI: cc = CC::L;  break;
            case MethodOp::LeI: cc = CC::LE; break;
            case MethodOp::GtI: cc = CC::G;  break;
            case MethodOp::GeI: cc = CC::GE; break;
            case MethodOp::EqI: cc = CC::E;  break;
            case MethodOp::NeI: cc = CC::NE; break;
            default: break;
            }
            e.setcc_zext(cc, Reg::RAX);
            store_val(e, ins.a, Reg::RAX);
            break;
        }
        case MethodOp::EqB:
        case MethodOp::NeB:
            load_val(e, fn, Reg::RAX, ins.b);
            e.test(Reg::RAX, Reg::RAX);
            e.setcc_zext(CC::NE, Reg::RAX);
            load_val(e, fn, Reg::RCX, ins.c);
            e.test(Reg::RCX, Reg::RCX);
            e.setcc_zext(CC::NE, Reg::RCX);
            e.cmp(Reg::RAX, Reg::RCX);
            e.setcc_zext(ins.op == MethodOp::EqB ? CC::E : CC::NE, Reg::RAX);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::Jump:
            e.jmp(pc_labels[ins.target]);
            break;
        case MethodOp::JumpFalse:
            load_val(e, fn, Reg::RAX, ins.a);
            e.test(Reg::RAX, Reg::RAX);
            e.jcc(CC::E, pc_labels[ins.target]);
            break;
        case MethodOp::JumpTrue:
            load_val(e, fn, Reg::RAX, ins.a);
            e.test(Reg::RAX, Reg::RAX);
            e.jcc(CC::NE, pc_labels[ins.target]);
            break;
        case MethodOp::RangeInit:
            load_val(e, fn, Reg::RDX, ins.d); // step
            e.test(Reg::RDX, Reg::RDX);
            e.jcc(CC::E, add_trap(kTrapRangeZero, ins_pc_off));
            load_val(e, fn, Reg::RAX, ins.b); // start
            load_val(e, fn, Reg::RCX, ins.c); // end
            store_val(e, ins.a, Reg::RAX);
            store_val(e, static_cast<std::uint16_t>(ins.a + 1), Reg::RCX);
            store_val(e, static_cast<std::uint16_t>(ins.a + 2), Reg::RDX);
            e.xor32(Reg::RAX, Reg::RAX);
            store_val(e, static_cast<std::uint16_t>(ins.a + 3), Reg::RAX);
            break;
        case MethodOp::IterNext: {
            // r[a]=cur, r[a+1]=end, r[a+2]=step, r[a+3]=done; writes r[b]=cur, branches to target if done.
            e.mov_load(Reg::R8, Reg::RBP, slot_disp(static_cast<std::uint16_t>(ins.a + 3)));
            e.test(Reg::R8, Reg::R8);
            e.jcc(CC::NE, pc_labels[ins.target]);
            e.mov_load(Reg::RAX, Reg::RBP, slot_disp(ins.a));
            e.mov_load(Reg::RCX, Reg::RBP, slot_disp(static_cast<std::uint16_t>(ins.a + 1)));
            e.mov_load(Reg::RDX, Reg::RBP, slot_disp(static_cast<std::uint16_t>(ins.a + 2)));
            Label step_neg, check_done;
            e.test(Reg::RDX, Reg::RDX);
            e.jcc(CC::S, step_neg);
            e.cmp(Reg::RAX, Reg::RCX);
            e.jcc(ins.flag ? CC::G : CC::GE, pc_labels[ins.target]);
            e.jmp(check_done);
            e.bind(step_neg);
            e.cmp(Reg::RAX, Reg::RCX);
            e.jcc(ins.flag ? CC::L : CC::LE, pc_labels[ins.target]);
            e.bind(check_done);
            // Yield cur
            store_val(e, ins.b, Reg::RAX);
            // Advance cur; mark done if inclusive && cur == end or add overflows
            Label mark_done, after_iter;
            if (ins.flag) {
                e.cmp(Reg::RAX, Reg::RCX);
                e.jcc(CC::E, mark_done);
            }
            e.add(Reg::RAX, Reg::RDX);
            e.jcc(CC::O, mark_done);
            store_val(e, ins.a, Reg::RAX);
            e.jmp(after_iter);
            e.bind(mark_done);
            e.mov_imm(Reg::R8, 1);
            store_val(e, static_cast<std::uint16_t>(ins.a + 3), Reg::R8);
            e.bind(after_iter);
            break;
        }
        case MethodOp::Call: {
            if (ins.target >= fn_labels.size() || ins.c > 6) return false;
            // Check & increment call_depth, update peak_calls
            e.mov_load(Reg::RAX, Reg::R15, kCtxCallDepth);
            e.cmp_rm(Reg::RAX, Reg::R15, kCtxCallLimit);
            e.jcc(CC::AE, add_trap(kTrapCallDepth, ins_pc_off));
            e.add_imm(Reg::RAX, 1);
            e.mov_store(Reg::R15, kCtxCallDepth, Reg::RAX);
            e.mov_load(Reg::RCX, Reg::R15, kCtxPeakCalls);
            e.cmp(Reg::RAX, Reg::RCX);
            e.cmovcc(CC::A, Reg::RCX, Reg::RAX);
            e.mov_store(Reg::R15, kCtxPeakCalls, Reg::RCX);

            for (std::uint16_t k = 0; k < ins.c; ++k) {
                load_val(e, fn, kArgRegs[k], static_cast<std::uint16_t>(ins.b + k));
            }
            e.call_rel32(*fn_labels[ins.target]);
            e.dec_mem64(Reg::R15, kCtxCallDepth);
            e.cmp_mem32_imm(Reg::R15, kCtxTrapCode, 0);
            unwinds.push_back({Label{}, ins_pc_off});
            e.jcc(CC::NE, unwinds.back().label);
            if (ins.has_result) {
                store_val(e, ins.a, Reg::RAX);
            }
            break;
        }
        case MethodOp::PrintI64:
            e.mov_load(kCArg0, Reg::R15, kCtxOutput);
            load_val(e, fn, kCArg1, ins.b);
            e.mov_imm64_reloc(Reg::RAX, static_cast<std::uint32_t>(RuntimeSymbolId::PrintI64));
            e.call_reg(Reg::RAX);
            break;
        case MethodOp::PrintBool:
            e.mov_load(kCArg0, Reg::R15, kCtxOutput);
            load_val(e, fn, kCArg1, ins.b);
            e.mov_imm64_reloc(Reg::RAX, static_cast<std::uint32_t>(RuntimeSymbolId::PrintBool));
            e.call_reg(Reg::RAX);
            break;
        case MethodOp::PrintStr: {
            if (ins.target >= rodata_str_spans.size()) return false;
            const auto [str_off, str_len] = rodata_str_spans[ins.target];
            e.mov_load(kCArg0, Reg::R15, kCtxOutput);
            e.mov_imm64_reloc(kCArg1, static_cast<std::uint32_t>(RuntimeSymbolId::RodataBase),
                              static_cast<std::int32_t>(str_off));
            e.mov_imm(kCArg2, static_cast<std::int64_t>(str_len));
            e.mov_imm64_reloc(Reg::RAX, static_cast<std::uint32_t>(RuntimeSymbolId::PrintStr));
            e.call_reg(Reg::RAX);
            break;
        }
        case MethodOp::MonotonicNs:
            e.mov_imm64_reloc(Reg::RAX, static_cast<std::uint32_t>(RuntimeSymbolId::MonotonicNs));
            e.call_reg(Reg::RAX);
            if (ins.has_result) store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::AbsI: {
            load_val(e, fn, Reg::RAX, ins.b);
            e.mov(Reg::RDX, Reg::RAX);
            e.neg(Reg::RDX);
            e.jcc(CC::O, add_trap(kTrapOverflow, ins_pc_off));
            e.test(Reg::RAX, Reg::RAX);
            e.cmovcc(CC::S, Reg::RAX, Reg::RDX);
            store_val(e, ins.a, Reg::RAX);
            break;
        }
        case MethodOp::MinI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.cmp(Reg::RAX, Reg::RCX);
            e.cmovcc(CC::G, Reg::RAX, Reg::RCX);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::MaxI:
            load_val(e, fn, Reg::RAX, ins.b);
            load_val(e, fn, Reg::RCX, ins.c);
            e.cmp(Reg::RAX, Reg::RCX);
            e.cmovcc(CC::L, Reg::RAX, Reg::RCX);
            store_val(e, ins.a, Reg::RAX);
            break;
        case MethodOp::Return:
            load_val(e, fn, Reg::RAX, ins.a);
            e.jmp(epilogue);
            break;
        case MethodOp::ReturnVoid:
            e.xor32(Reg::RAX, Reg::RAX);
            e.jmp(epilogue);
            break;
        }
    }

    e.bind(pc_labels[n]);
    e.xor32(Reg::RAX, Reg::RAX);
    e.bind(epilogue);
    e.mov(Reg::RSP, Reg::RBP);
    e.pop(Reg::RBP);
    e.ret();

    // Cold-path trap stubs
    for (auto& t : traps) {
        e.bind(t.label);
        e.mov_store32_imm(Reg::R15, kCtxTrapCode, static_cast<std::int32_t>(t.code));
        e.mov_store32_imm(Reg::R15, kCtxTrapPc, static_cast<std::int32_t>(t.pc_offset));
        e.xor32(Reg::RAX, Reg::RAX);
        e.jmp(epilogue);
    }

    // Cold-path unwind stubs: append caller PC to ctx->trace_pcs[trace_len++] for `called from`
    for (auto& u : unwinds) {
        e.bind(u.label);
        e.mov_load32(Reg::RCX, Reg::R15, kCtxTraceLen);
        e.mov_load32(Reg::RDX, Reg::R15, kCtxTraceCap);
        e.cmp(Reg::RCX, Reg::RDX);
        Label skip;
        e.jcc(CC::AE, skip);
        e.mov_load(Reg::RDX, Reg::R15, kCtxTracePcs);
        e.mov(Reg::R8, Reg::RCX);
        e.shl_imm(Reg::R8, 2);
        e.add(Reg::RDX, Reg::R8);
        e.mov_store32_imm(Reg::RDX, 0, static_cast<std::int32_t>(u.call_pc));
        e.add_imm(Reg::RCX, 1);
        e.mov_store32(Reg::R15, kCtxTraceLen, Reg::RCX);
        e.bind(skip);
        e.xor32(Reg::RAX, Reg::RAX);
        e.jmp(epilogue);
    }

    return true;
}

} // namespace

std::optional<CompiledMethodImage> compile_method_module(const MethodModuleIR& ir) {
#if !HUA_X64_JIT_SUPPORTED
    (void)ir;
    return std::nullopt;
#else
    if (ir.functions.empty() || ir.entry_fn >= ir.functions.size()) return std::nullopt;
    const auto& entry_fn = ir.functions[ir.entry_fn];
    if (entry_fn.param_count > 6) return std::nullopt;

    CompiledMethodImage out;
    out.init_steps = ir.init_steps;
    out.entry_result_kind = entry_fn.result_kind;
    out.entry_param_count = entry_fn.param_count;
    out.strings = ir.strings;

    // Pack constant strings into .rodata
    std::vector<std::pair<std::uint32_t, std::uint32_t>> rodata_str_spans;
    rodata_str_spans.reserve(ir.rodata_strings.size());
    for (const auto& s : ir.rodata_strings) {
        const auto off = static_cast<std::uint32_t>(out.rodata.size());
        out.rodata.insert(out.rodata.end(), s.begin(), s.end());
        out.rodata.push_back(0);
        rodata_str_spans.emplace_back(off, static_cast<std::uint32_t>(s.size()));
    }
    if (out.rodata.empty()) out.rodata.push_back(0); // non-null rodata base

    X64Emitter e;
    std::vector<Label> fn_labels(ir.functions.size());
    std::vector<Label*> fn_label_ptrs(ir.functions.size());
    for (std::size_t i = 0; i < ir.functions.size(); ++i) fn_label_ptrs[i] = &fn_labels[i];

    // Emit C-ABI entry trampoline at offset 0: int32_t entry(MethodVmCtx* ctx)
    out.entry_offset = 0;
    e.push(Reg::RBP);
    e.push(Reg::RBX);
    e.push(Reg::R12);
    e.push(Reg::R13);
    e.push(Reg::R14);
    e.push(Reg::R15);
#if defined(_WIN32)
    e.push(Reg::RSI);
    e.push(Reg::RDI);
    e.sub_imm(Reg::RSP, 40); // 8 pushes + 8B retaddr = 72B -> +40 = 112B (16B aligned + 32B shadow)
    e.mov(Reg::R15, Reg::RCX);
#else
    e.sub_imm(Reg::RSP, 8);  // 6 pushes + 8B retaddr = 56B -> +8 = 64B (16B aligned)
    e.mov(Reg::R15, Reg::RDI);
#endif
    e.mov_load(Reg::R14, Reg::R15, kCtxStepsUsed);
    if (entry_fn.param_count > 0) {
        e.mov_load(Reg::RAX, Reg::R15, kCtxArgs);
        for (std::uint16_t p = 0; p < entry_fn.param_count; ++p) {
            e.mov_load(kArgRegs[p], Reg::RAX, static_cast<std::int32_t>(p) * 8);
        }
    }
    e.call_rel32(fn_labels[ir.entry_fn]);
    e.mov_store(Reg::R15, kCtxStepsUsed, Reg::R14);
    e.mov_store(Reg::R15, kCtxResultOut, Reg::RAX);
    e.mov_load32(Reg::RAX, Reg::R15, kCtxTrapCode);
#if defined(_WIN32)
    e.add_imm(Reg::RSP, 40);
    e.pop(Reg::RDI);
    e.pop(Reg::RSI);
#else
    e.add_imm(Reg::RSP, 8);
#endif
    e.pop(Reg::R15);
    e.pop(Reg::R14);
    e.pop(Reg::R13);
    e.pop(Reg::R12);
    e.pop(Reg::RBX);
    e.pop(Reg::RBP);
    e.ret();

    // Emit each function in the module
    for (std::size_t i = 0; i < ir.functions.size(); ++i) {
        while (e.buf.size() & 15u) e.nop(); // 16B-align each function entry
        e.bind(fn_labels[i]);
        if (!emit_function(e, ir.functions[i], fn_label_ptrs, rodata_str_spans)) {
            return std::nullopt;
        }
    }

    out.text = std::move(e.buf);
    out.relocs.reserve(e.relocs.size());
    for (const auto& r : e.relocs) out.relocs.push_back({r.text_offset, r.symbol_id, r.addend});
    out.pclntab.reserve(e.pclntab.size());
    for (const auto& p : e.pclntab) out.pclntab.push_back({p.pc_offset, p.file_id, p.line, p.col, p.fn_id, p.start_offset, p.end_offset});
    return out;
#endif
}

std::optional<LoadedMethodImage> load_method_image(const CompiledMethodImage& image) {
#if !HUA_X64_JIT_SUPPORTED
    (void)image;
    return std::nullopt;
#else
    if (image.text.empty() || image.entry_offset >= image.text.size()) return std::nullopt;
    LoadedMethodImage loaded;
    loaded.entry_offset = image.entry_offset;
    loaded.init_steps = image.init_steps;
    loaded.entry_result_kind = image.entry_result_kind;
    loaded.entry_param_count = image.entry_param_count;
    loaded.rodata = image.rodata;
    if (loaded.rodata.empty()) loaded.rodata.push_back(0);
    loaded.pclntab = image.pclntab;
    loaded.strings = image.strings;

    std::vector<x64::Reloc> xrelocs;
    xrelocs.reserve(image.relocs.size());
    for (const auto& r : image.relocs) xrelocs.push_back({r.text_offset, r.symbol_id, r.addend});

    loaded.code_base = x64::CodeArena::instance().publish_relocated(
        image.text.data(), image.text.size(), xrelocs, loaded.rodata.data(), &symbol_resolver_thunk);
    if (!loaded.code_base) return std::nullopt;
    return loaded;
#endif
}

std::int32_t LoadedMethodImage::execute(MethodVmCtx& ctx) const noexcept {
    if (!code_base) return -1;
    ctx.rodata = rodata.data();
    using EntryFn = std::int32_t(*)(MethodVmCtx*);
    auto fn = reinterpret_cast<EntryFn>(static_cast<std::uint8_t*>(code_base) + entry_offset);
    return fn(&ctx);
}

Diagnostic LoadedMethodImage::build_trap_diagnostic(const MethodVmCtx& ctx, const SourceSpan& entry_site) const {
    auto lookup_span = [&](std::uint32_t pc) -> SourceSpan {
        if (pclntab.empty()) return entry_site;
        auto it = std::upper_bound(pclntab.begin(), pclntab.end(), pc,
            [](std::uint32_t v, const MethodPcLn& entry) { return v < entry.pc_offset; });
        if (it != pclntab.begin()) --it;
        SourceSpan sp;
        if (it->file_id < strings.size()) sp.file_id = strings[it->file_id];
        sp.start_offset = it->start_offset;
        sp.end_offset = it->end_offset;
        sp.line = it->line;
        sp.column = it->col;
        return sp;
    };

    const SourceSpan trap_span = lookup_span(ctx.trap_pc);
    std::string code = "E4002";
    std::string msg = "integer overflow";
    bool untraced = false;
    switch (ctx.trap_code) {
    case kTrapOverflow:
        code = "E4002"; msg = "integer overflow"; break;
    case kTrapDivZero:
        code = "E4004"; msg = "division by zero"; break;
    case kTrapBudget:
        code = "E4099"; msg = "execution step limit exceeded (" + std::to_string(ctx.step_limit) + ")";
        untraced = true; break;
    case kTrapCallDepth:
        code = "E4099"; msg = "function call depth limit exceeded (" + std::to_string(ctx.call_limit) + ")";
        break;
    case kTrapShiftRange:
        code = "E4005"; msg = "shift count must be in 0..64"; break;
    case kTrapShiftOverflow:
        code = "E4002"; msg = "integer overflow"; break;
    case kTrapRangeZero:
        code = "E4005"; msg = "range step cannot be zero"; break;
    default:
        code = "E6001"; msg = "native execution trap"; break;
    }

    Diagnostic diag(code, trap_span, msg);
    if (!untraced) {
        for (std::uint32_t i = 0; i < ctx.trace_len; ++i) {
            diag.add_context(lookup_span(ctx.trace_pcs[i]), "called from");
        }
        if (!entry_site.file_id.empty()) {
            diag.add_context(entry_site, "called from");
        }
    }
    return diag;
}

} // namespace hua
