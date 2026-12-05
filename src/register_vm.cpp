// Typed register execution of verified bytecode (R1 scalars, R2 values).
//
// A function is translated once, at its first call, from its stack bytecode into code for
// two register files whose use is known statically: 8-byte scalar registers (int, float,
// bool) and Value registers for every other kind. Parameters, locals and iterators get
// fixed registers, operand-stack depth d maps to temporary T(d) in the file its entry
// uses, scalar constants sit in a per-function block copied in at entry, and other
// constants are read in place from the function's pool. Block scopes vanish (names
// resolve at translation time). Scalar instructions check no types at run time (D5,
// 2026-11-08); Value instructions run the frame VM's own steps for that bytecode
// instruction (enforce_type, copy_value, read_only, read_field, index_value,
// invoke_builtin, enforce_return, the enum completeness check pop() makes ...), so their
// results and diagnostics are the frame VM's.
//
// Supported: constants; locals and parameters of any kind (not `mut` parameters);
// Bind/Load/LocateName+Store; Binary/Unary; jumps; scopes; int ranges and for-loops over
// slices and maps; struct field reads (Member) and index reads (Index) outside write
// paths; Check{Index,Slice}; array, struct and map literals; `?` propagation; direct
// calls to translated functions; builtin and standard calls that neither call back nor
// suspend; Return. Anything else (write paths through fields or indexes, method calls,
// closures, defer, multiple values, tasks, external functions) rejects the whole
// function, and a function calling a rejected one is rejected too.
//
// Errors are located at the failing instruction and gain one "called from" per register
// frame, as frame VM traces do. Budget steps count register instructions (D4).
#include "hua/vm.hpp"
#include "hua/method_jit.hpp"
#include "register_native.hpp"
#include "hua/runtime.hpp"
#include "hua/tasks.hpp"
#include "hua/file.hpp"
#include "hua/enum_value.hpp"
#include "hua/location.hpp"
#include <algorithm>
#include <set>
#include <bit>
#include <cstdlib>
#include <cmath>
#include <functional>
#include <limits>
namespace hua {
namespace {
// The frame VM checks the step budget and cancellation outside its per-instruction
// handler, so those diagnostics carry no "called from" trace; this carrier passes them
// through the register frames' handlers unchanged.
struct Untraced { Diagnostic error; };
enum class Kind : std::uint8_t { Void, Int, Float, Bool, Any, Function, Builtin, Target, Location, Bad };
bool scalar(Kind k){return k==Kind::Int||k==Kind::Float||k==Kind::Bool;}
bool data(Kind k){return scalar(k)||k==Kind::Any;}
Kind scalar_kind(std::string_view type){
    if(type=="int")return Kind::Int;if(type=="float")return Kind::Float;if(type=="bool")return Kind::Bool;return Kind::Bad;
}
// Kind of a declared parameter/return type: a scalar register or a Value register.
Kind declared_kind(std::string_view type){if(type.empty()||type=="void")return Kind::Bad;auto k=scalar_kind(type);return k==Kind::Bad?Kind::Any:k;}
enum class R : std::uint8_t {
    Mov, IntToFloat,
    AddI, SubI, MulI, FloorDivI, ModI, LtI, LeI, GtI, GeI, EqI, NeI,
    BitAndI, BitOrI, BitXorI, ShlI, ShrI,
    AddF, SubF, MulF, DivF, LtF, LeF, GtF, GeF, EqF, NeF,
    EqB, NeB, NotB, NegI, NegF,
    Binary, Unary, // general evaluation of scalar operands with a scalar result
    Jump, JumpFalse, JumpTrue,
    RangeInit, IterNext,
    Call, CallBuiltin, Return, ReturnVoid, ReturnValue,
    ListLen, ListGetI, ListSetI, ListAppendI,
    PlainMakeStruct, PlainInitField, PlainBind, PlainField,
    // Value instructions (frame VM semantics of the bytecode instruction at origin).
    VMov, VLoad, VLoadGlobal, VBind, VStore, VBinary, VUnary, VJumpFalse, VJumpTrue, VCheck,
    VMember, VIndex, VCheckIndex, VCheckSlice, VPropagate,
    VMakeArray, VAppend, VMakeStruct, VInitField, VMakeMap, VMapInsert, VSliceInit, VIterNext,
    VBox, VLocateIndex, VStoreLocation,
};
// Register operand fields: `regs` marks which of a,b,c,d are registers, `values` which of
// those name Value registers (the rest are scalar registers).
constexpr std::uint8_t fa=1,fb=2,fc=4,fd=8;
struct Ins { R op; Kind x{}; std::uint8_t regs{}, values{}; std::uint16_t a{}, b{}, c{}, d{}; std::uint32_t t{}; std::uint8_t temps{}; };
constexpr std::uint16_t temp_tag=0x8000, const_tag=0x4000, index_mask=0x3fff;
Value box(RegisterValue v,Kind k){
    switch(k){case Kind::Int:return Value(v.i);case Kind::Float:return Value(v.f);case Kind::Bool:return Value(v.i!=0);default:return Value{};}
}
bool unbox(const Value& v,Kind k,RegisterValue& out){
    switch(k){
    case Kind::Int:if(auto p=hua::get_if<std::int64_t>(&v.data)){out.i=*p;return true;}return false;
    case Kind::Float:if(auto p=hua::get_if<double>(&v.data)){out.f=*p;return true;}return false;
    case Kind::Bool:if(auto p=hua::get_if<bool>(&v.data)){out.i=*p;return true;}return false;
    default:return false;
    }
}
Kind kind_of(const Value& v){
    switch(v.data.index()){case 1:return Kind::Bool;case 2:return Kind::Int;case 3:return Kind::Float;default:return Kind::Bad;}
}
[[noreturn]] void invalid(const SourceSpan& s){runtime_error(s,"invalid VM instruction/stack state","E6001");}
// vm.cpp's writable(): whether a value may be lent to a `mut` parameter.
bool writable(const Value& v){if(auto p=cget_if<PlainRecord>(&v.data))return p->writable;if(auto p=hua::get_if<RngValue>(&v.data))return p->writable;if(auto p=hua::get_if<DequeValue>(&v.data))return p->writable;if(auto p=hua::get_if<BufferValue>(&v.data))return p->writable;if(auto p=hua::get_if<ListValue>(&v.data))return p->writable;if(auto p=cget_if<SliceValue>(&v.data))return p->writable;if(auto p=hua::get_if<StructValue>(&v.data))return p->writable;if(auto p=hua::get_if<MapValue>(&v.data))return p->writable;if(auto p=cget_if<ResultValue>(&v.data))return p->writable;return false;}
// `mut` parameters of handle types borrow the handle (no struct write path is involved).
bool handle_type(std::string_view t){return t=="Buffer"||t.starts_with("List<")||t.starts_with("map[")||t.starts_with("Deque<")||t=="Rng";}
// pop()'s check for a struct value leaving the operand stack.
void popped(const Value& v,const SourceSpan& s){if(auto o=hua::get_if<StructValue>(&v.data))require_complete_enum(*o->data,s);}
// Result kind of a general operator, taken from the evaluator itself on sample operands.
Kind general_result(std::string_view text,Kind l,Kind r,bool contextual){
    auto sample=[](Kind k,bool right){return k==Kind::Int?Value(std::int64_t(right?2:7)):k==Kind::Float?Value(right?0.5:2.5):Value(!right);};
    try{auto out=binary_value(text,sample(l,false),sample(r,true),{},contextual);auto k=kind_of(out);return k;}catch(...){return Kind::Bad;}
}
Kind general_unary(std::string_view text,Kind k){
    try{auto out=unary_value(text,k==Kind::Int?Value(std::int64_t(7)):k==Kind::Float?Value(2.5):Value(true),{});return kind_of(out);}catch(...){return Kind::Bad;}
}
}
struct VirtualMachine::RegisterCode {
    std::vector<Ins> code;
    std::vector<const std::shared_ptr<const PlainRecordLayout>*> plain_builds;
    std::vector<const Instruction*> origin;
    std::vector<RegisterValue> constants;
    std::vector<Value> value_constants;
    const Node* function{};
    std::uint16_t registers{}, constant_base{}, values{}, locations{};
    std::vector<Kind> parameter_kinds;
    std::vector<std::string> parameter_types, returns;
    std::vector<bool> parameter_mut;
    Kind result{Kind::Void};
    std::vector<const Node*> callees;
    std::vector<RegisterCode*> callee_code;
    std::vector<std::vector<Kind>> call_arguments; // argument kinds per callee index
    std::vector<bool> scalar_calls; // every argument is a scalar of its parameter's kind (no conversion)
    struct Builtin { std::string name; const BuiltinInfo* info{}; std::vector<Kind> kinds; };
    std::vector<Builtin> builtins;
    struct FusedList { std::uint32_t inner_builtin{}, unwrap_builtin{}; const Instruction* unwrap_origin{}; };
    std::vector<FusedList> fused_lists;
    struct PlainFieldInfo { const PlainRecordLayout* layout{}; unsigned offset{}; };
    std::vector<PlainFieldInfo> plain_fields;
    std::vector<Binding*> globals;
    std::vector<std::string> types; // declared local types used by VStore
    mutable std::vector<std::unique_ptr<AccessCache>> caches;
    struct NativeLoopSlot {
        std::size_t back_edge{};
        std::size_t header{};
        mutable bool return_mode{false};
        mutable unsigned entries{};
        mutable bool failed{false};
        mutable std::unique_ptr<register_native::ScalarLoop> compiled;
    };
    std::vector<NativeLoopSlot> native_loops;
    mutable bool method_jit_attempted{false};
    mutable std::optional<LoadedMethodImage> method_jit;
    const SourceSpan& span(std::size_t pc) const {return origin[pc]->span;}
    AccessCache& cache(std::size_t pc) const {auto& c=caches[pc];if(!c)c=std::make_unique<AccessCache>();return *c;}
};
namespace {
using NativeOp = register_native::Op;

std::optional<NativeOp> native_op(const Ins& instruction) {
    if (instruction.values) return {};
    switch (instruction.op) {
    case R::Mov:
        if (instruction.x == Kind::Int || instruction.x == Kind::Bool) return NativeOp::Move;
        return {};
    case R::NegI: return NativeOp::Neg;
    case R::NotB: return NativeOp::Not;
    case R::AddI: return NativeOp::Add;
    case R::SubI: return NativeOp::Subtract;
    case R::MulI: return NativeOp::Multiply;
    case R::FloorDivI: return NativeOp::Divide;
    case R::ModI: return NativeOp::Remainder;
    case R::BitAndI: return NativeOp::And;
    case R::BitOrI: return NativeOp::Or;
    case R::BitXorI: return NativeOp::Xor;
    case R::ShlI: return NativeOp::Shl;
    case R::ShrI: return NativeOp::Shr;
    case R::LtI: return NativeOp::Less;
    case R::LeI: return NativeOp::LessEqual;
    case R::GtI: return NativeOp::Greater;
    case R::GeI: return NativeOp::GreaterEqual;
    case R::EqI: case R::EqB: return NativeOp::Equal;
    case R::NeI: case R::NeB: return NativeOp::NotEqual;
    case R::Jump: return NativeOp::Jump;
    case R::JumpFalse: return NativeOp::JumpFalse;
    case R::JumpTrue: return NativeOp::JumpTrue;
    case R::Return:
        if (instruction.x == Kind::Int || instruction.x == Kind::Bool) return NativeOp::Return;
        return {};
    default: return {};
    }
}

bool is_int_bool_plain_layout(const PlainRecordLayout* layout) {
    if (!layout || layout->fields.empty() || layout->fields.size() > 8) return false;
    for (const auto& f : layout->fields) {
        if (f.child || (f.tag != 1 && f.tag != 2) || f.offset >= layout->fields.size()) return false;
    }
    return true;
}

bool native_candidate_op(const Ins& instruction) {
    if (native_op(instruction).has_value()) return true;
    switch (instruction.op) {
    case R::IterNext: return instruction.x != Kind::Bool;
    case R::ListLen:
    case R::ListGetI:
    case R::ListSetI:
    case R::ListAppendI:
    case R::PlainMakeStruct:
    case R::PlainInitField:
    case R::PlainBind:
    case R::PlainField:
    case R::VMov:
    case R::VLoad:
    case R::VBind:
    case R::VStore:
    case R::VBinary:
    case R::VIndex:
    case R::VCheckIndex:
    case R::VLocateIndex:
    case R::VStoreLocation:
    case R::VCheck:
    case R::Call:
    case R::CallBuiltin:
        return true;
    default:
        return false;
    }
}

template <class Slot>
void find_native_loops(const std::vector<Ins>& instructions, unsigned constant_base,
                       std::vector<Slot>& slots) {
    if (instructions.size() > 512 || constant_base > 48 || instructions.empty()) return;
    std::vector<std::pair<std::size_t, std::size_t>> back_edges; // (header, back_edge)
    for (std::size_t pc = 0; pc < instructions.size(); ++pc) {
        const auto& instruction = instructions[pc];
        if (instruction.op == R::Jump && instruction.t < pc) {
            back_edges.emplace_back(instruction.t, pc);
        }
    }
    if (back_edges.empty()) return;
    for (std::size_t idx = 0; idx < back_edges.size(); ++idx) {
        const auto [header, back_edge] = back_edges[idx];
        // Compile innermost loops: skip only if another loop is nested inside or partially overlaps [header .. back_edge].
        bool has_inner_or_partial = false;
        for (std::size_t j = 0; j < back_edges.size(); ++j) {
            if (j == idx) continue;
            const auto [oh, ob] = back_edges[j];
            if (ob < header || oh > back_edge) continue; // disjoint
            if (oh < header && ob > back_edge) continue; // strictly enclosing outer loop: inner loop is fine
            has_inner_or_partial = true;
            break;
        }
        if (has_inner_or_partial) continue;
        // Every op inside [header .. back_edge] must be supported, and no branch may escape beyond back_edge + 1.
        bool ok = true;
        for (std::size_t pc = header; pc <= back_edge; ++pc) {
            const auto& ins = instructions[pc];
            if (!native_candidate_op(ins)) { ok = false; break; }
            if (ins.op == R::Jump || ins.op == R::JumpFalse || ins.op == R::JumpTrue || ins.op == R::IterNext) {
                if (pc != back_edge && (ins.t <= pc || ins.t > back_edge + 1)) { ok = false; break; }
            }
        }
        if (!ok) continue;
        // Check if [back_edge + 1 .. end) is a clean scalar suffix ending in R::Return (Int/Bool).
        bool return_mode = false;
        if (idx + 1 == back_edges.size() && back_edge + 1 < instructions.size() &&
            instructions.back().op == R::Return &&
            (instructions.back().x == Kind::Int || instructions.back().x == Kind::Bool)) {
            return_mode = true;
            for (std::size_t pc = back_edge + 1; pc < instructions.size(); ++pc) {
                const auto& ins = instructions[pc];
                if (!native_candidate_op(ins) || ins.op == R::IterNext) { return_mode = false; break; }
                if ((ins.op == R::Jump || ins.op == R::JumpFalse || ins.op == R::JumpTrue) &&
                    (ins.t <= pc || ins.t >= instructions.size())) { return_mode = false; break; }
            }
        }
        Slot slot;
        slot.back_edge = back_edge;
        slot.header = header;
        slot.return_mode = return_mode;
        slots.push_back(std::move(slot));
    }
}

template <class RegisterCode>
struct NativeLoopLowerer {
    const std::function<const PlainRecordLayout*(const std::string&)>& plain_layout_of;
    std::vector<register_native::Instruction> out;
    std::vector<std::int64_t> constants;
    std::vector<register_native::PlainInput> plain_inputs;
    std::vector<register_native::ListInput> list_inputs;
    std::vector<register_native::MapInput> map_inputs;
    std::vector<register_native::BufInput> buf_inputs;
    std::vector<register_native::StrInput> str_inputs;
    std::vector<int> list_slot_of;
    std::vector<int> map_slot_of;
    std::vector<int> buf_slot_of;
    std::vector<register_native::RangeGuard> range_guards;

    struct SymStr {
        bool valid{false};
        int str_slot{-1};
        unsigned num_reg{0};
        bool has_num{false};
    };
    struct PendingLoc {
        bool valid{false};
        int map_slot{-1};
        bool is_int_key{false};
        unsigned key_reg{0};
        int prefix_slot{-1};
    };
    std::vector<SymStr> sym_strs;
    std::vector<PendingLoc> pending_locs;
    std::vector<PendingLoc> pending_gets;
    std::vector<bool> v_discard_ok;
    std::vector<std::optional<std::int64_t>> known_const_s;
    std::vector<int> vload_src_map;

    int add_const_str(std::string_view lit) {
        for (std::size_t k = 0; k < str_inputs.size(); ++k)
            if (str_inputs[k].is_const && str_inputs[k].literal == lit) return static_cast<int>(k);
        str_inputs.push_back({true, 0, std::string(lit)});
        return static_cast<int>(str_inputs.size() - 1);
    }
    int add_var_str(unsigned root_vreg) {
        for (std::size_t k = 0; k < str_inputs.size(); ++k)
            if (!str_inputs[k].is_const && str_inputs[k].value_reg == root_vreg) return static_cast<int>(k);
        str_inputs.push_back({false, root_vreg, {}});
        return static_cast<int>(str_inputs.size() - 1);
    }
    int add_map(unsigned root_vreg, std::uint8_t key_kind, bool written) {
        for (std::size_t k = 0; k < map_inputs.size(); ++k) {
            if (map_inputs[k].value_reg == root_vreg) {
                if (map_inputs[k].key_kind != key_kind) return -1;
                if (written) map_inputs[k].written = true;
                return static_cast<int>(k);
            }
        }
        map_inputs.push_back({root_vreg, key_kind, written});
        return static_cast<int>(map_inputs.size() - 1);
    }
    int add_buf(unsigned root_vreg, bool written) {
        for (std::size_t k = 0; k < buf_inputs.size(); ++k) {
            if (buf_inputs[k].value_reg == root_vreg) {
                if (written) buf_inputs[k].written = true;
                return static_cast<int>(k);
            }
        }
        buf_inputs.push_back({root_vreg, written});
        return static_cast<int>(buf_inputs.size() - 1);
    }
    int resolve_handle(unsigned vreg) const {
        unsigned cur = vreg;
        for (int hops = 0; hops < 8; ++hops) {
            if (cur >= vload_src_map.size()) return -1;
            if (vload_src_map[cur] < 0) return static_cast<int>(cur);
            cur = static_cast<unsigned>(vload_src_map[cur]);
        }
        return -1;
    }
    unsigned orig_scalar_count{};
    unsigned param_count{};
    unsigned next_reg{};
    unsigned max_inline_depth{};

    struct PlainSlot {
        const PlainRecordLayout* layout{};
        unsigned base{};
        unsigned fields{};
    };

    // Constant placeholder tag (patched after all regs are allocated).
    static constexpr unsigned kConstTag = 0x40000000u;

    unsigned const_reg(std::int64_t val) {
        for (std::size_t i = 0; i < constants.size(); ++i)
            if (constants[i] == val) return kConstTag | static_cast<unsigned>(i);
        constants.push_back(val);
        return kConstTag | static_cast<unsigned>(constants.size() - 1);
    }

    unsigned alloc_reg() {
        if (next_reg >= 64) return 64;
        return next_reg++;
    }

    unsigned alloc_regs(unsigned count) {
        if (next_reg + count > 64) return 64;
        const unsigned base = next_reg;
        next_reg += count;
        return base;
    }

    bool resolve_plain_layouts(const RegisterCode& fn,
                               std::vector<const PlainRecordLayout*>& layouts) const {
        layouts.assign(fn.values, nullptr);
        std::size_t v_idx = 0;
        for (std::size_t k = 0; k < fn.parameter_kinds.size(); ++k) {
            if (fn.parameter_kinds[k] == Kind::Any) {
                if (!fn.parameter_mut[k] && v_idx < layouts.size())
                    layouts[v_idx] = plain_layout_of(fn.parameter_types[k]);
                ++v_idx;
            }
        }
        bool changed = true;
        for (int pass = 0; pass < 8 && changed; ++pass) {
            changed = false;
            auto set_layout = [&](std::uint16_t reg, const PlainRecordLayout* l) {
                if (!l || (reg & const_tag) || reg >= layouts.size()) return;
                if (!layouts[reg]) { layouts[reg] = l; changed = true; }
            };
            for (const auto& i : fn.code) {
                switch (i.op) {
                case R::PlainMakeStruct:
                    if (i.t > 0 && i.t <= fn.plain_builds.size())
                        set_layout(i.a, fn.plain_builds[i.t - 1]->get());
                    break;
                case R::PlainField:
                    if (i.t < fn.plain_fields.size())
                        set_layout(i.b, fn.plain_fields[i.t].layout);
                    break;
                case R::PlainBind:
                case R::VMov:
                case R::VLoad:
                case R::VStore:
                    if (!(i.b & const_tag) && i.b < layouts.size() && layouts[i.b])
                        set_layout(i.a, layouts[i.b]);
                    if (!(i.a & const_tag) && i.a < layouts.size() && layouts[i.a])
                        set_layout(i.b, layouts[i.a]);
                    break;
                case R::Call:
                    if (i.x == Kind::Any && i.t < fn.callee_code.size() && fn.callee_code[i.t]) {
                        const auto* callee = fn.callee_code[i.t];
                        if (callee->returns.size() == 1)
                            set_layout(i.a, plain_layout_of(callee->returns[0]));
                    }
                    break;
                default:
                    break;
                }
            }
        }
        return true;
    }

    bool emit_plain_copy(const PlainSlot& dst, const PlainSlot& src, unsigned total_weight) {
        if (dst.layout != src.layout || !dst.layout) return false;
        for (unsigned f = 0; f < dst.fields; ++f) {
            out.push_back({NativeOp::Move, dst.base + f, src.base + f, 0, 0, f == 0 ? total_weight : 0u});
        }
        return true;
    }

    bool inline_callee(const RegisterCode& callee,
                       const std::vector<unsigned>& scalar_args,
                       const std::vector<PlainSlot>& plain_args,
                       Kind ret_kind, unsigned ret_scalar_dst, const PlainSlot* ret_plain_dst,
                       std::vector<const RegisterCode*>& active,
                       unsigned depth) {
        if (depth >= 4 || callee.code.empty() || callee.code.size() > 64) return false;
        if (std::find(active.begin(), active.end(), &callee) != active.end()) return false;
        // Disallow backward jumps (loops) inside inlined callees.
        for (std::size_t pc = 0; pc < callee.code.size(); ++pc) {
            const auto& ci = callee.code[pc];
            if ((ci.op == R::Jump || ci.op == R::JumpFalse || ci.op == R::JumpTrue) && ci.t <= pc) return false;
        }
        if (depth + 1 > max_inline_depth) max_inline_depth = depth + 1;

        std::vector<const PlainRecordLayout*> callee_layouts;
        resolve_plain_layouts(callee, callee_layouts);

        // Allocate scalar registers for callee's scalar locals/temps.
        const unsigned s_base = alloc_regs(callee.constant_base);
        if (s_base >= 64) return false;
        auto map_s = [&](std::uint16_t reg) -> unsigned {
            if (reg < callee.constant_base) return s_base + reg;
            return const_reg(std::bit_cast<std::int64_t>(callee.constants[reg - callee.constant_base]));
        };

        // Allocate PlainSlots for callee's Value registers.
        std::vector<PlainSlot> v_slots(callee.values);
        std::size_t s_param = 0, p_param = 0, v_param = 0;
        for (std::size_t k = 0; k < callee.parameter_kinds.size(); ++k) {
            if (callee.parameter_mut[k]) return false;
            const Kind pk = callee.parameter_kinds[k];
            if (pk == Kind::Int || pk == Kind::Bool) {
                if (s_param >= scalar_args.size()) return false;
                out.push_back({NativeOp::Move, s_base + static_cast<unsigned>(s_param), scalar_args[s_param], 0, 0, 0});
                ++s_param;
            } else if (pk == Kind::Any) {
                if (p_param >= plain_args.size()) return false;
                const auto& pa = plain_args[p_param++];
                if (!pa.layout || pa.layout->name != callee.parameter_types[k] || !is_int_bool_plain_layout(pa.layout)) return false;
                const unsigned base = alloc_regs(pa.fields);
                if (base >= 64) return false;
                v_slots[v_param] = {pa.layout, base, pa.fields};
                emit_plain_copy(v_slots[v_param], pa, 0);
                ++v_param;
            } else {
                return false;
            }
        }
        for (std::size_t v = v_param; v < callee.values; ++v) {
            if (callee_layouts[v] && is_int_bool_plain_layout(callee_layouts[v])) {
                const unsigned fc = static_cast<unsigned>(callee_layouts[v]->fields.size());
                const unsigned base = alloc_regs(fc);
                if (base >= 64) return false;
                v_slots[v] = {callee_layouts[v], base, fc};
            }
        }

        // Charge 1 VM step for the R::Call instruction itself.
        out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});

        active.push_back(&callee);
        std::vector<std::size_t> pc_map(callee.code.size() + 1, 0);
        std::vector<std::pair<std::size_t, std::size_t>> local_fixups;
        std::vector<std::size_t> exit_fixups;

        const bool ok = [&]() -> bool {
            for (std::size_t pc = 0; pc < callee.code.size(); ++pc) {
                pc_map[pc] = out.size();
                const auto& ci = callee.code[pc];
                if (ci.op == R::Return) {
                    if (ret_kind != Kind::Int && ret_kind != Kind::Bool) return false;
                    out.push_back({NativeOp::Move, ret_scalar_dst, map_s(ci.a), 0, 0, 1});
                    if (pc + 1 < callee.code.size()) {
                        exit_fixups.push_back(out.size());
                        out.push_back({NativeOp::Jump, 0, 0, 0, 0, 0});
                    }
                    continue;
                }
                if (ci.op == R::ReturnValue) {
                    if (ret_kind != Kind::Any || !ret_plain_dst || ci.x != Kind::Any || (ci.a & const_tag) || ci.a >= v_slots.size()) return false;
                    if (!emit_plain_copy(*ret_plain_dst, v_slots[ci.a], 1)) return false;
                    if (pc + 1 < callee.code.size()) {
                        exit_fixups.push_back(out.size());
                        out.push_back({NativeOp::Jump, 0, 0, 0, 0, 0});
                    }
                    continue;
                }
                if (!emit_instruction(callee, ci, pc, map_s, v_slots, local_fixups, active, depth)) return false;
            }
            return true;
        }();
        active.pop_back();
        if (!ok) return false;

        const std::size_t after_call = out.size();
        pc_map[callee.code.size()] = after_call;
        for (const auto& [out_idx, target_pc] : local_fixups) {
            if (target_pc > callee.code.size()) return false;
            out[out_idx].target = pc_map[target_pc];
        }
        for (const auto out_idx : exit_fixups) out[out_idx].target = after_call;
        return true;
    }

    template <class MapScalar>
    bool emit_instruction(const RegisterCode& fn, const Ins& i, std::size_t /*pc*/,
                          const MapScalar& map_s, const std::vector<PlainSlot>& v_slots,
                          std::vector<std::pair<std::size_t, std::size_t>>& fixups,
                          std::vector<const RegisterCode*>& active,
                          unsigned depth) {
        if (const auto nop = native_op(i)) {
            if (depth == 0 && !known_const_s.empty()) {
                if (!branch(*nop) && *nop != NativeOp::Return && i.a < known_const_s.size()) {
                    if (*nop == NativeOp::Move && i.b >= fn.constant_base) {
                        known_const_s[i.a] = std::bit_cast<std::int64_t>(fn.constants[i.b - fn.constant_base]);
                    } else if (*nop == NativeOp::Move && i.b < known_const_s.size()) {
                        known_const_s[i.a] = known_const_s[i.b];
                    } else {
                        known_const_s[i.a].reset();
                    }
                }
            }
            if (branch(*nop)) {
                fixups.emplace_back(out.size(), i.t);
                out.push_back({*nop, *nop == NativeOp::Jump ? 0u : map_s(i.a), 0, 0, 0, 1});
            } else if (*nop == NativeOp::Return) {
                out.push_back({NativeOp::Return, map_s(i.a), 0, 0, 0, 1});
            } else if (*nop == NativeOp::Move || *nop == NativeOp::Neg || *nop == NativeOp::Not) {
                out.push_back({*nop, map_s(i.a), map_s(i.b), 0, 0, 1});
            } else {
                out.push_back({*nop, map_s(i.a), map_s(i.b), map_s(i.c), 0, 1});
            }
            return true;
        }
        switch (i.op) {
        case R::ListLen: {
            if (depth != 0 || (i.b & const_tag) || i.b >= list_slot_of.size() || list_slot_of[i.b] < 0) return false;
            out.push_back({NativeOp::ListLen, map_s(i.a), static_cast<unsigned>(list_slot_of[i.b]), 0, 0, 1});
            return true;
        }
        case R::ListGetI: {
            if (depth != 0 || (i.b & const_tag) || i.b >= list_slot_of.size() || list_slot_of[i.b] < 0) return false;
            out.push_back({NativeOp::ListGet, map_s(i.a), static_cast<unsigned>(list_slot_of[i.b]), map_s(i.c), 0, 1});
            return true;
        }
        case R::ListSetI: {
            if (depth != 0 || (i.b & const_tag) || i.b >= list_slot_of.size() || list_slot_of[i.b] < 0) return false;
            out.push_back({NativeOp::ListSet, map_s(i.a), static_cast<unsigned>(list_slot_of[i.b]), map_s(i.c), 0, 1, map_s(i.d)});
            return true;
        }
        case R::ListAppendI: {
            if (depth != 0 || (i.b & const_tag) || i.b >= list_slot_of.size() || list_slot_of[i.b] < 0) return false;
            out.push_back({NativeOp::ListAppend, map_s(i.a), static_cast<unsigned>(list_slot_of[i.b]), map_s(i.c), 0, 1});
            return true;
        }
        case R::PlainMakeStruct: {
            if ((i.a & const_tag) || i.a >= v_slots.size() || !v_slots[i.a].layout) return false;
            const auto& slot = v_slots[i.a];
            const unsigned z = const_reg(0);
            for (unsigned f = 0; f < slot.fields; ++f)
                out.push_back({NativeOp::Move, slot.base + f, z, 0, 0, f == 0 ? 1u : 0u});
            return true;
        }
        case R::PlainInitField: {
            if ((i.a & const_tag) || i.a >= v_slots.size() || !v_slots[i.a].layout || i.c >= v_slots[i.a].fields) return false;
            const unsigned dst = v_slots[i.a].base + i.c;
            if (i.x == Kind::Bool) {
                out.push_back({NativeOp::NotEqual, dst, map_s(i.b), const_reg(0), 0, 1});
            } else if (i.x == Kind::Int) {
                out.push_back({NativeOp::Move, dst, map_s(i.b), 0, 0, 1});
            } else {
                return false;
            }
            return true;
        }
        case R::PlainField: {
            if (i.x != Kind::Int && i.x != Kind::Bool) return false;
            if ((i.b & const_tag) || i.b >= v_slots.size() || i.t >= fn.plain_fields.size()) return false;
            const auto& pf = fn.plain_fields[i.t];
            const auto& slot = v_slots[i.b];
            if (slot.layout != pf.layout || pf.offset >= slot.fields) return false;
            out.push_back({NativeOp::Move, map_s(i.a), slot.base + pf.offset, 0, 0, 1});
            return true;
        }
        case R::PlainBind:
        case R::VMov:
        case R::VLoad: {
            if (depth == 0 && (i.op == R::VLoad || i.op == R::VMov)) {
                if (!(i.a & const_tag) && i.a < sym_strs.size()) {
                    if (i.b & const_tag) {
                        const auto& cv = fn.value_constants[i.b & index_mask];
                        if (const auto* s = hua::string_data(&cv.data)) {
                            sym_strs[i.a] = {true, add_const_str(*s), 0, false};
                            out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                            return true;
                        }
                    } else if (i.b < sym_strs.size() && sym_strs[i.b].valid) {
                        sym_strs[i.a] = sym_strs[i.b];
                        out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                        return true;
                    } else if (i.b < list_slot_of.size() && !v_slots[i.a].layout &&
                               ((list_slot_of[i.a] >= 0 && list_slot_of[i.a] == list_slot_of[i.b]) ||
                                (i.a < vload_src_map.size() && vload_src_map[i.a] == static_cast<int>(i.b)))) {
                        out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                        return true;
                    }
                }
            }
            if ((i.a & const_tag) || (i.b & const_tag) || i.a >= v_slots.size() || i.b >= v_slots.size()) return false;
            if (i.op == R::PlainBind) {
                const auto& op = *fn.origin[&i - fn.code.data()];
                if (!op.type.empty() && (!v_slots[i.b].layout || v_slots[i.b].layout->name != op.type)) return false;
            }
            return emit_plain_copy(v_slots[i.a], v_slots[i.b], 1);
        }
        case R::VStore: {
            const Kind sk = static_cast<Kind>((i.t >> 8) & 0xf);
            const bool compound = (i.t & 1) != 0;
            if (compound || i.x != Kind::Any || sk != Kind::Any) return false;
            if ((i.a & const_tag) || (i.b & const_tag) || i.a >= v_slots.size() || i.b >= v_slots.size()) return false;
            const std::size_t type_idx = (i.t >> 16);
            if (type_idx == 0 || type_idx > fn.types.size()) return false;
            if (!v_slots[i.b].layout || v_slots[i.b].layout->name != fn.types[type_idx - 1]) return false;
            return emit_plain_copy(v_slots[i.a], v_slots[i.b], 1);
        }
        case R::VBind: {
            if (depth == 0 && i.x == Kind::Any) {
                const Kind sk = static_cast<Kind>((i.t >> 8) & 0xf);
                const auto& op = *fn.origin[&i - fn.code.data()];
                if (sk == Kind::Any && !(i.a & const_tag) && !(i.b & const_tag) &&
                    i.a < sym_strs.size() && i.b < sym_strs.size() && sym_strs[i.b].valid &&
                    (op.type.empty() || op.type == "string")) {
                    sym_strs[i.a] = sym_strs[i.b];
                    out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                    return true;
                }
            }
            return false;
        }
        case R::VBinary: {
            if (depth == 0) {
                const auto& op = *fn.origin[&i - fn.code.data()];
                const Kind lk = static_cast<Kind>((i.t >> 24) & 0xf);
                const Kind rk = static_cast<Kind>((i.t >> 20) & 0xf);
                if (op.text == "+" && lk == Kind::Any && rk == Kind::Any &&
                    !(i.a & const_tag) && i.a < sym_strs.size()) {
                    // Support: const_str + SymStr{"", num_reg} -> SymStr{const_str, num_reg}
                    std::optional<int> prefix_slot;
                    if (i.b & const_tag) {
                        const auto& cv = fn.value_constants[i.b & index_mask];
                        if (const auto* s = hua::string_data(&cv.data)) prefix_slot = add_const_str(*s);
                    } else if (i.b < sym_strs.size() && sym_strs[i.b].valid && !sym_strs[i.b].has_num) {
                        prefix_slot = sym_strs[i.b].str_slot;
                    }
                    if (prefix_slot && !(i.c & const_tag) && i.c < sym_strs.size() &&
                        sym_strs[i.c].valid && sym_strs[i.c].has_num && sym_strs[i.c].str_slot < 0) {
                        sym_strs[i.a] = {true, *prefix_slot, sym_strs[i.c].num_reg, true};
                        out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                        return true;
                    }
                }
            }
            return false;
        }
        case R::VLocateIndex: {
            if (depth == 0 && i.a < pending_locs.size()) {
                const Kind bk = static_cast<Kind>((i.t >> 24) & 0xf);
                const Kind ik = static_cast<Kind>((i.t >> 20) & 0xf);
                if (bk == Kind::Any && !(i.b & const_tag)) {
                    const int map_root = resolve_handle(i.b);
                    if (map_root >= 0) {
                        if (ik == Kind::Int) {
                            const int ms = add_map(static_cast<unsigned>(map_root), 1, true);
                            if (ms < 0) return false;
                            pending_locs[i.a] = {true, ms, true, map_s(i.c), -1};
                            out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                            return true;
                        }
                        if (ik == Kind::Any && !(i.c & const_tag) && i.c < sym_strs.size() &&
                            sym_strs[i.c].valid && sym_strs[i.c].has_num) {
                            const int ms = add_map(static_cast<unsigned>(map_root), 2, true);
                            if (ms < 0) return false;
                            const int ps = sym_strs[i.c].str_slot >= 0 ? sym_strs[i.c].str_slot : add_const_str("");
                            pending_locs[i.a] = {true, ms, false, sym_strs[i.c].num_reg, ps};
                            out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                            return true;
                        }
                    }
                }
            }
            return false;
        }
        case R::VStoreLocation: {
            if (depth == 0 && i.x == Kind::Int && i.c < pending_locs.size() && pending_locs[i.c].valid) {
                const auto& op = *fn.origin[&i - fn.code.data()];
                if (op.text != "=") return false;
                const auto loc = pending_locs[i.c];
                pending_locs[i.c] = {};
                if (loc.is_int_key) {
                    out.push_back({NativeOp::MapPutI, 64, static_cast<unsigned>(loc.map_slot), loc.key_reg, 0, 1, map_s(i.b), 0});
                } else {
                    out.push_back({NativeOp::MapPutPrefixI, 64, static_cast<unsigned>(loc.map_slot), loc.key_reg, 0, 1, map_s(i.b), static_cast<unsigned>(loc.prefix_slot)});
                }
                if (!(i.a & const_tag) && i.a < v_discard_ok.size()) v_discard_ok[i.a] = true;
                return true;
            }
            return false;
        }
        case R::VIndex: {
            if (depth == 0 && !(i.a & const_tag) && i.a < pending_gets.size()) {
                const Kind bk = static_cast<Kind>((i.t >> 24) & 0xf);
                const Kind ik = static_cast<Kind>((i.t >> 20) & 0xf);
                if (bk == Kind::Any && !(i.b & const_tag)) {
                    const int map_root = resolve_handle(i.b);
                    if (map_root >= 0) {
                        if (ik == Kind::Int) {
                            const int ms = add_map(static_cast<unsigned>(map_root), 1, false);
                            if (ms < 0) return false;
                            pending_gets[i.a] = {true, ms, true, map_s(i.c), -1};
                            out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                            return true;
                        }
                        if (ik == Kind::Any && !(i.c & const_tag) && i.c < sym_strs.size() &&
                            sym_strs[i.c].valid && sym_strs[i.c].has_num) {
                            const int ms = add_map(static_cast<unsigned>(map_root), 2, false);
                            if (ms < 0) return false;
                            const int ps = sym_strs[i.c].str_slot >= 0 ? sym_strs[i.c].str_slot : add_const_str("");
                            pending_gets[i.a] = {true, ms, false, sym_strs[i.c].num_reg, ps};
                            out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                            return true;
                        }
                    }
                }
            }
            return false;
        }
        case R::CallBuiltin: {
            if (depth != 0 || i.t >= fn.builtins.size()) return false;
            const auto& b = fn.builtins[i.t];
            // 1. strings.format_int(num, 10) or str(num) -> symbolic decimal string
            if (b.name == "$std$strings$format_int" && i.c == 2 && b.kinds.size() == 2 &&
                b.kinds[0] == Kind::Int && b.kinds[1] == Kind::Int && i.x == Kind::Any &&
                !(i.a & const_tag) && i.a < sym_strs.size()) {
                const std::uint16_t base_r = static_cast<std::uint16_t>(i.b + 1);
                if (base_r < known_const_s.size() && known_const_s[base_r] == 10) {
                    const unsigned saved_num = alloc_reg();
                    if (saved_num >= 64) return false;
                    out.push_back({NativeOp::Move, saved_num, map_s(i.b), 0, 0, 1});
                    sym_strs[i.a] = {true, -1, saved_num, true};
                    return true;
                }
            }
            if (b.name == "str" && i.c == 1 && b.kinds.size() == 1 && b.kinds[0] == Kind::Int &&
                i.x == Kind::Any && !(i.a & const_tag) && i.a < sym_strs.size()) {
                const unsigned saved_num = alloc_reg();
                if (saved_num >= 64) return false;
                out.push_back({NativeOp::Move, saved_num, map_s(i.b), 0, 0, 1});
                sym_strs[i.a] = {true, -1, saved_num, true};
                return true;
            }
            // 2. maps.get_or(m, key, fallback_int) -> int
            if (b.name == "$std$maps$get_or" && i.c == 3 && b.kinds.size() == 3 &&
                b.kinds[0] == Kind::Any && b.kinds[2] == Kind::Int && i.x == Kind::Int) {
                const int map_root = resolve_handle(i.d);
                if (map_root < 0) return false;
                if (b.kinds[1] == Kind::Int) {
                    const int ms = add_map(static_cast<unsigned>(map_root), 1, false);
                    if (ms < 0) return false;
                    out.push_back({NativeOp::MapGetOrI, map_s(i.a), static_cast<unsigned>(ms), map_s(static_cast<std::uint16_t>(i.b + 1)), 0, 1, map_s(static_cast<std::uint16_t>(i.b + 2)), 0});
                    return true;
                }
                if (b.kinds[1] == Kind::Any && i.d + 1 < sym_strs.size() && sym_strs[i.d + 1].valid && sym_strs[i.d + 1].has_num) {
                    const int ms = add_map(static_cast<unsigned>(map_root), 2, false);
                    if (ms < 0) return false;
                    const int ps = sym_strs[i.d + 1].str_slot >= 0 ? sym_strs[i.d + 1].str_slot : add_const_str("");
                    out.push_back({NativeOp::MapGetOrPrefixI, map_s(i.a), static_cast<unsigned>(ms), sym_strs[i.d + 1].num_reg, 0, 1, map_s(static_cast<std::uint16_t>(i.b + 2)), static_cast<unsigned>(ps)});
                    return true;
                }
            }
            // 3. has(m, key) -> bool
            if (b.name == "has" && i.c == 2 && b.kinds.size() == 2 && b.kinds[0] == Kind::Any && i.x == Kind::Bool) {
                const int map_root = resolve_handle(i.d);
                if (map_root < 0) return false;
                if (b.kinds[1] == Kind::Int) {
                    const int ms = add_map(static_cast<unsigned>(map_root), 1, false);
                    if (ms < 0) return false;
                    out.push_back({NativeOp::MapHasI, map_s(i.a), static_cast<unsigned>(ms), map_s(static_cast<std::uint16_t>(i.b + 1)), 0, 1});
                    return true;
                }
                if (b.kinds[1] == Kind::Any && i.d + 1 < sym_strs.size() && sym_strs[i.d + 1].valid && sym_strs[i.d + 1].has_num) {
                    const int ms = add_map(static_cast<unsigned>(map_root), 2, false);
                    if (ms < 0) return false;
                    const int ps = sym_strs[i.d + 1].str_slot >= 0 ? sym_strs[i.d + 1].str_slot : add_const_str("");
                    out.push_back({NativeOp::MapHasPrefixI, map_s(i.a), static_cast<unsigned>(ms), sym_strs[i.d + 1].num_reg, 0, 1, 0, static_cast<unsigned>(ps)});
                    return true;
                }
            }
            // 4. unwrap(m[key]) -> int
            if (b.name == "unwrap" && i.c == 1 && b.kinds.size() == 1 && b.kinds[0] == Kind::Any &&
                i.x == Kind::Int && i.d < pending_gets.size() && pending_gets[i.d].valid) {
                const auto g = pending_gets[i.d];
                pending_gets[i.d] = {};
                if (g.is_int_key) {
                    out.push_back({NativeOp::MapGetI, map_s(i.a), static_cast<unsigned>(g.map_slot), g.key_reg, 0, 1});
                } else {
                    out.push_back({NativeOp::MapGetPrefixI, map_s(i.a), static_cast<unsigned>(g.map_slot), g.key_reg, 0, 1, 0, static_cast<unsigned>(g.prefix_slot)});
                }
                return true;
            }
            // 5. buffer.write_str(b, s) / buffer.write_int(b, n)
            if (b.name == "$std$buffer$write_str" && i.c == 2 && b.kinds.size() == 2 &&
                b.kinds[0] == Kind::Any && b.kinds[1] == Kind::Any && (i.x == Kind::Void || i.x == Kind::Any)) {
                const int buf_root = resolve_handle(i.d);
                if (buf_root < 0) return false;
                int str_slot = -1;
                if (i.d + 1 < sym_strs.size() && sym_strs[i.d + 1].valid && !sym_strs[i.d + 1].has_num) {
                    str_slot = sym_strs[i.d + 1].str_slot;
                } else {
                    const int sroot = resolve_handle(static_cast<unsigned>(i.d + 1));
                    if (sroot >= 0) str_slot = add_var_str(static_cast<unsigned>(sroot));
                }
                if (str_slot < 0) return false;
                const int bs = add_buf(static_cast<unsigned>(buf_root), true);
                out.push_back({NativeOp::BufWriteStr, 64, static_cast<unsigned>(bs), 0, 0, 1, 0, static_cast<unsigned>(str_slot)});
                if (i.x == Kind::Any && !(i.a & const_tag) && i.a < v_discard_ok.size()) v_discard_ok[i.a] = true;
                return true;
            }
            if (b.name == "$std$buffer$write_int" && i.c == 2 && b.kinds.size() == 2 &&
                b.kinds[0] == Kind::Any && b.kinds[1] == Kind::Int && (i.x == Kind::Void || i.x == Kind::Any)) {
                const int buf_root = resolve_handle(i.d);
                if (buf_root < 0) return false;
                const int bs = add_buf(static_cast<unsigned>(buf_root), true);
                out.push_back({NativeOp::BufWriteInt, 64, static_cast<unsigned>(bs), map_s(static_cast<std::uint16_t>(i.b + 1)), 0, 1});
                if (i.x == Kind::Any && !(i.a & const_tag) && i.a < v_discard_ok.size()) v_discard_ok[i.a] = true;
                return true;
            }
            return false;
        }
        case R::VCheckIndex: {
            if (depth == 0 && i.x == Kind::Any && !(i.a & const_tag) && resolve_handle(i.a) >= 0) {
                out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                return true;
            }
            return false;
        }
        case R::VCheck: {
            if (depth == 0 && !(i.a & const_tag) && i.a < v_discard_ok.size() && v_discard_ok[i.a]) {
                out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
                return true;
            }
            if ((i.a & const_tag) || i.a >= v_slots.size() || !v_slots[i.a].layout) return false;
            out.push_back({NativeOp::Nop, 0, 0, 0, 0, 1});
            return true;
        }
        case R::Call: {
            if (i.t >= fn.callee_code.size() || !fn.callee_code[i.t]) return false;
            const auto& callee = *fn.callee_code[i.t];
            const auto& arg_kinds = fn.call_arguments[i.t];
            if (arg_kinds.size() != callee.parameter_kinds.size()) return false;
            std::vector<unsigned> scalar_args;
            std::vector<PlainSlot> plain_args;
            for (std::size_t k = 0; k < arg_kinds.size(); ++k) {
                if (callee.parameter_mut[k]) return false;
                if (arg_kinds[k] == Kind::Int || arg_kinds[k] == Kind::Bool) {
                    if (callee.parameter_kinds[k] != arg_kinds[k]) return false;
                    scalar_args.push_back(map_s(static_cast<std::uint16_t>(i.b + k)));
                } else if (arg_kinds[k] == Kind::Any) {
                    if (callee.parameter_kinds[k] != Kind::Any) return false;
                    const std::uint16_t vreg = static_cast<std::uint16_t>(i.d + k);
                    if ((vreg & const_tag) || vreg >= v_slots.size() || !v_slots[vreg].layout) return false;
                    plain_args.push_back(v_slots[vreg]);
                } else {
                    return false;
                }
            }
            unsigned ret_s = 0;
            const PlainSlot* ret_p = nullptr;
            if (i.x == Kind::Int || i.x == Kind::Bool) {
                if (callee.result != i.x) return false;
                ret_s = map_s(i.a);
            } else if (i.x == Kind::Any) {
                if (callee.result != Kind::Any || (i.a & const_tag) || i.a >= v_slots.size() || !v_slots[i.a].layout) return false;
                if (callee.returns.size() != 1 || callee.returns[0] != v_slots[i.a].layout->name) return false;
                ret_p = &v_slots[i.a];
            } else {
                return false;
            }
            return inline_callee(callee, scalar_args, plain_args, i.x, ret_s, ret_p, active, depth);
        }
        default:
            return false;
        }
    }
};

template <class RegisterCode>
std::unique_ptr<register_native::ScalarLoop> compile_native_loop(
    const RegisterCode& root,
    const typename RegisterCode::NativeLoopSlot& slot,
    const std::function<const PlainRecordLayout*(const std::string&)>& plain_layout_of) {
    const auto back_edge = slot.back_edge;
    const auto header = slot.header;
    const bool return_mode = slot.return_mode;
    const std::size_t region_end = return_mode ? root.code.size() : (back_edge + 1);

    NativeLoopLowerer<RegisterCode> lower{plain_layout_of};
    lower.orig_scalar_count = root.constant_base;
    lower.next_reg = root.constant_base;
    lower.constants.reserve(root.constants.size() + 4);
    for (const auto& value : root.constants) lower.constants.push_back(std::bit_cast<std::int64_t>(value));

    // Discover List<int> Value registers used in [header..region_end) (propagating through VLoad/VMov handle copies).
    lower.list_slot_of.assign(root.values, -1);
    std::vector<int> vload_src(root.values, -1);
    std::vector<bool> v_written_non_alias(root.values, false);
    for (std::size_t pc = header; pc < region_end; ++pc) {
        const auto& i = root.code[pc];
        if ((i.op == R::VLoad || i.op == R::VMov) && !(i.a & const_tag) && !(i.b & const_tag) &&
            i.a < root.values && i.b < root.values && i.a != i.b) {
            if (vload_src[i.a] == -1) vload_src[i.a] = static_cast<int>(i.b);
            else if (vload_src[i.a] != static_cast<int>(i.b)) v_written_non_alias[i.a] = true;
        } else if ((i.regs & fa) && (i.values & fa) && !(i.a & const_tag) && i.a < root.values) {
            v_written_non_alias[i.a] = true;
        }
    }
    auto resolve_list_root = [&](unsigned vreg) -> int {
        unsigned cur = vreg;
        for (int hops = 0; hops < 8; ++hops) {
            if (v_written_non_alias[cur]) return -1;
            if (vload_src[cur] < 0) return static_cast<int>(cur);
            cur = static_cast<unsigned>(vload_src[cur]);
        }
        return -1;
    };
    for (std::size_t pc = header; pc < region_end; ++pc) {
        const auto& i = root.code[pc];
        if (i.op == R::ListLen || i.op == R::ListGetI || i.op == R::ListSetI || i.op == R::ListAppendI) {
            if ((i.b & const_tag) || i.b >= root.values) return {};
            const int root_v = resolve_list_root(i.b);
            if (root_v < 0) return {};
            int& s = lower.list_slot_of[static_cast<std::size_t>(root_v)];
            if (s < 0) {
                s = static_cast<int>(lower.list_inputs.size());
                lower.list_inputs.push_back({static_cast<unsigned>(root_v), false, 0});
            }
            if (i.op == R::ListSetI || i.op == R::ListAppendI) lower.list_inputs[s].written = true;
            // Also tag every VLoad alias along the chain with the same slot.
            unsigned cur = i.b;
            for (int hops = 0; hops < 8 && cur != static_cast<unsigned>(root_v); ++hops) {
                lower.list_slot_of[cur] = s;
                cur = static_cast<unsigned>(vload_src[cur]);
            }
        }
    }
    std::vector<bool> v_written_in_region = v_written_non_alias;
    for (std::size_t v = 0; v < root.values; ++v) {
        if (vload_src[v] >= 0 && lower.list_slot_of[v] < 0) v_written_in_region[v] = true;
    }

    // Initialize symbolic string / pending map / handle alias tracking for [header..region_end).
    lower.sym_strs.assign(root.values, {});
    lower.pending_locs.assign(root.locations, {});
    lower.pending_gets.assign(root.values, {});
    lower.v_discard_ok.assign(root.values, false);
    lower.known_const_s.assign(root.constant_base, std::nullopt);
    lower.vload_src_map = vload_src;

    // Discover PlainRecord layouts for Value registers in root.
    std::vector<const PlainRecordLayout*> root_layouts;
    lower.resolve_plain_layouts(root, root_layouts);

    // Determine which Value registers are referenced in [header..region_end) and in [0..header).
    std::vector<bool> v_used(root.values, false);
    std::vector<bool> v_prefix(root.values, false);
    auto mark_v_used = [&](std::size_t pc, std::vector<bool>& dst) {
        const auto& i = root.code[pc];
        if ((i.regs & fa) && (i.values & fa) && !(i.a & const_tag) && i.a < root.values) dst[i.a] = true;
        if ((i.regs & fb) && (i.values & fb) && !(i.b & const_tag) && i.b < root.values) dst[i.b] = true;
        if ((i.regs & fc) && (i.values & fc) && !(i.c & const_tag) && i.c < root.values) dst[i.c] = true;
        if ((i.regs & fd) && (i.values & fd) && !(i.d & const_tag) && i.d < root.values) dst[i.d] = true;
        if (i.op == R::Call && i.t < root.call_arguments.size()) {
            const auto& ak = root.call_arguments[i.t];
            for (std::size_t k = 0; k < ak.size(); ++k)
                if (ak[k] == Kind::Any && i.d + k < root.values) dst[i.d + k] = true;
        }
    };
    for (std::size_t pc = 0; pc < header; ++pc) mark_v_used(pc, v_prefix);
    for (std::size_t pc = header; pc < region_end; ++pc) mark_v_used(pc, v_used);

    // Any Value register written before header AND used in [header..region_end) is live-in.
    std::vector<bool> v_written_before(root.values, false);
    {
        std::size_t vp = 0;
        for (std::size_t k = 0; k < root.parameter_kinds.size(); ++k) {
            if (root.parameter_kinds[k] == Kind::Any) {
                if (vp < root.values) v_written_before[vp] = true;
                ++vp;
            }
        }
        for (std::size_t pc = 0; pc < header; ++pc) {
            const auto& i = root.code[pc];
            if ((i.regs & fa) && (i.values & fa) && !(i.a & const_tag) && i.a < root.values) v_written_before[i.a] = true;
        }
    }

    std::vector<typename NativeLoopLowerer<RegisterCode>::PlainSlot> root_slots(root.values);
    // First allocate params for live-in PlainRecord Value registers (non-PlainRecord handles like Map/Buffer/String are validated on demand).
    for (unsigned v = 0; v < root.values; ++v) {
        if (!v_used[v] || !v_written_before[v] || lower.list_slot_of[v] >= 0) continue;
        if (!is_int_bool_plain_layout(root_layouts[v])) continue;
        const unsigned fc = static_cast<unsigned>(root_layouts[v]->fields.size());
        const unsigned base = lower.alloc_regs(fc);
        if (base >= 64) return {};
        root_slots[v] = {root_layouts[v], base, fc};
        lower.plain_inputs.push_back({v, root_layouts[v], fc, base, v_written_in_region[v]});
    }
    lower.param_count = lower.next_reg;
    // Then allocate locals for loop-local and prefix-only PlainRecord Value registers.
    for (unsigned v = 0; v < root.values; ++v) {
        if (lower.list_slot_of[v] >= 0) continue;
        if (v_used[v] && v_written_before[v]) continue;
        if (!v_used[v] && !v_prefix[v]) continue;
        if (!is_int_bool_plain_layout(root_layouts[v])) continue;
        const unsigned fc = static_cast<unsigned>(root_layouts[v]->fields.size());
        const unsigned base = lower.alloc_regs(fc);
        if (base >= 64) return {};
        root_slots[v] = {root_layouts[v], base, fc};
    }

    auto map_root_s = [&](std::uint16_t reg) -> unsigned {
        if (reg < root.constant_base) return reg;
        return NativeLoopLowerer<RegisterCode>::kConstTag | static_cast<unsigned>(reg - root.constant_base);
    };

    const bool has_iter_next = root.code[header].op == R::IterNext;
    if (has_iter_next) {
        for (std::size_t pc = header + 1; pc < back_edge; ++pc) {
            const auto& i = root.code[pc];
            if ((i.op == R::Jump || i.op == R::JumpFalse || i.op == R::JumpTrue) && i.t == header) return {};
        }
    }

    // Preserve scalar, RangeInit, and PlainRecord prefix [0..header) so range analysis knows initial field/counter values.
    std::vector<std::pair<std::size_t, std::size_t>> prefix_fixups;
    std::vector<const RegisterCode*> prefix_active{&root};
    for (std::size_t pc = 0; pc < header; ++pc) {
        const auto& i = root.code[pc];
        if (i.op == R::RangeInit) {
            lower.out.push_back({NativeOp::Move, i.a, map_root_s(i.b), 0, 0, 1});
            lower.out.push_back({NativeOp::Move, i.a + 1u, map_root_s(i.c), 0, 0, 0});
            lower.out.push_back({NativeOp::Move, i.a + 2u, map_root_s(i.d), 0, 0, 0});
            lower.out.push_back({NativeOp::Move, i.a + 3u, lower.const_reg(0), 0, 0, 0});
        } else if (const auto op = native_op(i)) {
            if (branch(*op)) {
                lower.out.push_back({NativeOp::Unknown, 0, 0, 0, 0, 1});
            } else if (*op == NativeOp::Move || *op == NativeOp::Neg || *op == NativeOp::Not) {
                lower.out.push_back({*op, map_root_s(i.a), map_root_s(i.b), 0, 0, 1});
            } else {
                lower.out.push_back({*op, map_root_s(i.a), map_root_s(i.b), map_root_s(i.c), 0, 1});
            }
        } else if (i.op == R::PlainMakeStruct || i.op == R::PlainInitField || i.op == R::PlainBind ||
                   i.op == R::PlainField || i.op == R::VMov || i.op == R::VLoad || i.op == R::VStore || i.op == R::VCheck) {
            if (!lower.emit_instruction(root, i, pc, map_root_s, root_slots, prefix_fixups, prefix_active, 0))
                lower.out.push_back({NativeOp::Unknown, 0, 0, 0, 0, 1});
        } else {
            lower.out.push_back({NativeOp::Unknown, 0, 0, 0, 0, 1});
        }
    }

    const std::size_t new_header = lower.out.size();
    std::vector<std::size_t> pc_map(root.code.size() + 1, 0);
    std::vector<std::pair<std::size_t, std::size_t>> fixups;
    std::vector<const RegisterCode*> active{&root};
    std::size_t new_back_edge = 0;

    for (std::size_t pc = header; pc < region_end; ++pc) {
        pc_map[pc] = lower.out.size();
        const auto& i = root.code[pc];
        if (pc == header && has_iter_next) {
            if (i.x == Kind::Bool) return {};
            const unsigned cur = i.a, end = i.a + 1, step = i.a + 2, done = i.a + 3;
            lower.range_guards.push_back({step, done});
            const unsigned cond = lower.alloc_reg();
            if (cond >= 64) return {};
            lower.out.push_back({NativeOp::Less, cond, cur, end, 0, 0});
            fixups.emplace_back(lower.out.size(), i.t);
            lower.out.push_back({NativeOp::JumpFalse, cond, 0, 0, 0, 1});
            lower.out.push_back({NativeOp::Move, i.b, cur, 0, 0, 0});
            continue;
        }
        if (pc == back_edge) {
            if (has_iter_next) {
                const unsigned cur = root.code[header].a;
                lower.out.push_back({NativeOp::Add, cur, cur, lower.const_reg(1), 0, 0});
            }
            new_back_edge = lower.out.size();
            fixups.emplace_back(lower.out.size(), header);
            lower.out.push_back({NativeOp::Jump, 0, 0, 0, 0, 1});
            continue;
        }
        if (i.op == R::IterNext) return {};
        if (!lower.emit_instruction(root, i, pc, map_root_s, root_slots, fixups, active, 0)) return {};
    }
    pc_map[region_end] = lower.out.size();

    const unsigned final_constant_base = lower.next_reg;
    if (final_constant_base > 64) return {};
    auto patch_reg = [&](unsigned& r) {
        if (r & NativeLoopLowerer<RegisterCode>::kConstTag) r = final_constant_base + (r & ~NativeLoopLowerer<RegisterCode>::kConstTag);
    };
    for (auto& ins : lower.out) {
        if (ins.op == NativeOp::Return || ins.op == NativeOp::JumpFalse || ins.op == NativeOp::JumpTrue) {
            patch_reg(ins.dst);
        } else if (ins.op == NativeOp::ListLen || ins.op == NativeOp::BufWriteStr) {
            // left is slot index, no scalar regs to patch.
        } else if (ins.op == NativeOp::ListGet || ins.op == NativeOp::ListAppend ||
                   ins.op == NativeOp::MapHasPrefixI || ins.op == NativeOp::MapGetPrefixI ||
                   ins.op == NativeOp::MapHasI || ins.op == NativeOp::MapGetI ||
                   ins.op == NativeOp::BufWriteInt) {
            patch_reg(ins.right);
        } else if (ins.op == NativeOp::ListSet || ins.op == NativeOp::MapPutPrefixI ||
                   ins.op == NativeOp::MapGetOrPrefixI || ins.op == NativeOp::MapPutI ||
                   ins.op == NativeOp::MapGetOrI) {
            patch_reg(ins.right);
            patch_reg(ins.extra);
        } else if (ins.op != NativeOp::Jump && ins.op != NativeOp::Nop && ins.op != NativeOp::Unknown) {
            patch_reg(ins.left);
            patch_reg(ins.right);
        }
    }
    for (const auto& [out_idx, target_pc] : fixups) {
        if (target_pc < header || target_pc > region_end) return {};
        lower.out[out_idx].target = pc_map[target_pc];
    }

    return register_native::ScalarLoop::compile(
        lower.out, lower.constants, final_constant_base,
        lower.orig_scalar_count, lower.param_count,
        std::move(lower.plain_inputs), std::move(lower.list_inputs),
        std::move(lower.map_inputs), std::move(lower.buf_inputs), std::move(lower.str_inputs),
        std::move(lower.range_guards),
        lower.max_inline_depth, new_header, new_back_edge, return_mode);
}

bool native_loops_enabled() {
#ifdef HUA_INTERNAL_PROFILE
    return false;
#else
    static const bool enabled = [] {
        const char* disabled = std::getenv("HUA_NO_NATIVE_LOOPS");
        return !disabled || !*disabled || *disabled == '0';
    }();
    return enabled;
#endif
}
}

struct RegisterTranslator {
    using RegisterCode=VirtualMachine::RegisterCode;
    struct Entry { Kind kind{Kind::Bad}; std::uint16_t reg{}; const Node* function{}; std::string builtin; Kind target_kind{}; bool target_mutable{}; std::uint32_t target_type{}; bool write_root{}; const PlainRecordLayout* plain{};
        bool same(const Entry& o)const{return kind==o.kind&&function==o.function&&builtin==o.builtin;} };
    struct Local { std::uint16_t reg; Kind kind; bool mutable_binding; std::uint32_t type; const PlainRecordLayout* plain{}; }; // type: index+1 into out.types, 0 unknown
    struct Iterator { bool range; std::uint16_t base, value; };
    const Code& code;RegisterCode& out;
    std::function<VirtualMachine::Binding*(const std::string&)> global;
    std::function<const VirtualMachine::FunctionLayout&(const Node*)> layout_of;
    std::function<const PlainRecordLayout*(const std::string&)> plain_layout_of;
    const std::vector<std::uint8_t>& write_mode;
    const std::vector<bool>& snapshot_load;
    const std::vector<const std::shared_ptr<const PlainRecordLayout>*>& plain_builds;
    const std::vector<bool>& plain_initializers;
    std::set<std::pair<std::size_t,std::size_t>>& boxed; // (label pc, depth) slots merged as Value
    std::vector<Entry> stack;
    std::vector<std::unordered_map<std::string,Local>> scopes;
    std::vector<Iterator> iterators;
    std::uint16_t locals{},vlocals{},max_depth{};
    std::unordered_map<std::size_t,std::vector<Entry>> labels; // stack shape at a branch target
    struct Retry {};
    std::unordered_map<std::size_t,std::size_t> placed;       // bytecode pc -> register pc
    std::vector<std::pair<std::size_t,std::size_t>> fixups;    // register pc, bytecode target
    std::vector<bool> is_target;
    std::size_t pc{};
    struct Reject {};
    std::uint16_t locations{};
    std::string why; // first rejection reason (diagnostics only)
    [[noreturn]] void reject(){throw Reject{};}
    static std::uint16_t T(std::size_t depth){return static_cast<std::uint16_t>(temp_tag|depth);}
    static std::uint8_t file(Kind k,std::uint8_t field){return k==Kind::Any?field:0;}
    std::uint16_t constant(RegisterValue v){
        for(std::size_t i=0;i<out.constants.size();++i)if(out.constants[i].i==v.i)return static_cast<std::uint16_t>(const_tag|i);
        if(out.constants.size()>=index_mask)reject();
        out.constants.push_back(v);return static_cast<std::uint16_t>(const_tag|(out.constants.size()-1));
    }
    std::uint16_t value_constant(const Value& v){
        if(out.value_constants.size()>=index_mask)reject();
        out.value_constants.push_back(v);return static_cast<std::uint16_t>(const_tag|(out.value_constants.size()-1));
    }
    std::uint16_t new_local(){if(locals>=index_mask)reject();return locals++;}
    std::uint16_t new_value(){if(vlocals>=index_mask)reject();return vlocals++;}
    std::uint16_t new_register(Kind k){return k==Kind::Any?new_value():new_local();}
    std::uint32_t type_index(const std::string& t){out.types.push_back(t);return static_cast<std::uint32_t>(out.types.size());}
    void emit(Ins i){out.code.push_back(i);out.origin.push_back(&code.instructions[pc]);}
    void push(Entry e){stack.push_back(std::move(e));if(stack.size()>max_depth)max_depth=static_cast<std::uint16_t>(stack.size());if(max_depth>=index_mask)reject();}
    Entry pop(){if(stack.empty())reject();auto e=std::move(stack.back());stack.pop_back();if(e.write_root&&code.instructions[pc].op!=Op::LocateIndex)reject();return e;}
    // Put the entry at depth d into T(d) (a branch or a call needs canonical temporaries).
    void canonical(std::size_t d){
        auto& e=stack[d];
        if(e.kind==Kind::Function||e.kind==Kind::Builtin)return; // a translation-time constant
        if(!data(e.kind)||e.write_root)reject();
        if(e.reg==T(d))return;
        if(e.kind==Kind::Any)emit({R::VMov,Kind::Any,fa|fb,fa|fb,T(d),e.reg});
        else emit({R::Mov,e.kind,fa|fb,0,T(d),e.reg});
        e.reg=T(d);
    }
    void canonical_all(){for(std::size_t d=0;d<stack.size();++d)canonical(d);}
    // Before local `reg` changes, entries still reading it get their own copy.
    void detach(std::uint16_t reg,bool value){for(std::size_t d=0;d<stack.size();++d)if(data(stack[d].kind)&&(stack[d].kind==Kind::Any)==value&&stack[d].reg==reg)canonical(d);}
    // The stack shape that reaches `target`: canonical temporaries, with the slots merged as
    // Value (a scalar on one path, a Value on another) boxed first.
    void arrive(std::size_t target){
        canonical_all();
        for(std::size_t d=0;d<stack.size();++d)if(boxed.contains({target,d})&&scalar(stack[d].kind)){
            emit({R::VBox,stack[d].kind,fa|fb,fa,T(d),stack[d].reg});stack[d].kind=Kind::Any;stack[d].reg=T(d);}
        if(auto found=labels.find(target);found!=labels.end()){
            if(found->second.size()!=stack.size())reject();
            for(std::size_t d=0;d<stack.size();++d)if(!found->second[d].same(stack[d])){
                const auto a=found->second[d].kind,b=stack[d].kind;
                if((scalar(a)&&b==Kind::Any)||(a==Kind::Any&&scalar(b))){boxed.insert({target,d});throw Retry{};}
                reject();}
        }else{std::vector<Entry> shape;for(auto& e:stack){Entry x;x.kind=e.kind;x.reg=e.reg;x.function=e.function;x.builtin=e.builtin;shape.push_back(std::move(x));}labels.emplace(target,std::move(shape));}
    }
    // A jump is emitted after arrive(): the boxing moves must precede it.
    void branch_to(std::size_t target){fixups.emplace_back(out.code.size()-1,target);}
    const Local* find(const std::string& name){for(auto s=scopes.rbegin();s!=scopes.rend();++s)if(auto f=s->find(name);f!=s->end())return &f->second;return nullptr;}
    static std::uint32_t kinds_bits(Kind l,Kind r,bool flag){return (static_cast<std::uint32_t>(l)<<24)|(static_cast<std::uint32_t>(r)<<20)|(flag?1u<<28:0u);}
    // Scalar operands: fast forms for the common operators, else general evaluation.
    void binary(std::string_view text,bool flag,std::uint16_t dst,const Entry& l,const Entry& r,Kind& result){
        R op=R::Binary;Kind k=Kind::Bad;
        if(l.kind==Kind::Int&&r.kind==Kind::Int){
            if(text=="+"){op=R::AddI;k=Kind::Int;}else if(text=="-"){op=R::SubI;k=Kind::Int;}else if(text=="*"){op=R::MulI;k=Kind::Int;}
            else if(text=="//"){op=R::FloorDivI;k=Kind::Int;}else if(text=="%"){op=R::ModI;k=Kind::Int;}
            else if(text=="&"){op=R::BitAndI;k=Kind::Int;}else if(text=="|"){op=R::BitOrI;k=Kind::Int;}
            else if(text=="^"){op=R::BitXorI;k=Kind::Int;}else if(text=="<<"){op=R::ShlI;k=Kind::Int;}
            else if(text==">>"){op=R::ShrI;k=Kind::Int;}
            else if(text=="<"){op=R::LtI;k=Kind::Bool;}else if(text=="<="){op=R::LeI;k=Kind::Bool;}else if(text==">"){op=R::GtI;k=Kind::Bool;}
            else if(text==">="){op=R::GeI;k=Kind::Bool;}else if(text=="=="){op=R::EqI;k=Kind::Bool;}else if(text=="!="){op=R::NeI;k=Kind::Bool;}
        }else if(l.kind==Kind::Float&&r.kind==Kind::Float){
            if(text=="+"){op=R::AddF;k=Kind::Float;}else if(text=="-"){op=R::SubF;k=Kind::Float;}else if(text=="*"){op=R::MulF;k=Kind::Float;}else if(text=="/"){op=R::DivF;k=Kind::Float;}
            else if(text=="<"){op=R::LtF;k=Kind::Bool;}else if(text=="<="){op=R::LeF;k=Kind::Bool;}else if(text==">"){op=R::GtF;k=Kind::Bool;}
            else if(text==">="){op=R::GeF;k=Kind::Bool;}else if(text=="=="){op=R::EqF;k=Kind::Bool;}else if(text=="!="){op=R::NeF;k=Kind::Bool;}
        }else if(l.kind==Kind::Bool&&r.kind==Kind::Bool){
            if(text=="=="){op=R::EqB;k=Kind::Bool;}else if(text=="!="){op=R::NeB;k=Kind::Bool;}
        }
        // The fast form must agree with the evaluator's result kind for these operands.
        const Kind general=general_result(text,l.kind,r.kind,flag);
        if(general==Kind::Bad||(op!=R::Binary&&general!=k))reject();
        if(op==R::Binary)k=general;
        emit({op,k,fa|fb|fc,0,dst,l.reg,r.reg,0,kinds_bits(l.kind,r.kind,flag)});result=k;
    }
    void run(const VirtualMachine::FunctionLayout& layout){
        const auto& ins=code.instructions;is_target.assign(ins.size()+1,false);
        if(write_mode.size()!=ins.size())reject();
        for(const auto& i:ins){if(i.op==Op::Jump||i.op==Op::JumpFalse||i.op==Op::JumpTrue||i.op==Op::IterNext){if(i.target>ins.size())reject();is_target[i.target]=true;}}
        scopes.emplace_back();
        // Scalar parameters take scalar registers 0..; the others Value registers 0..
        for(const auto& p:layout.parameters){
            auto k=declared_kind(p.type);if(k==Kind::Bad||(p.mutable_view&&!handle_type(p.type))){why="param:"+p.type+(p.mutable_view?":mut":"");reject();}
            out.parameter_kinds.push_back(k);out.parameter_types.push_back(p.type);out.parameter_mut.push_back(p.mutable_view);
            const PlainRecordLayout* pl=(k==Kind::Any&&!p.mutable_view)?plain_layout_of(p.type):nullptr;
            scopes.back()[p.name]=Local{new_register(k),k,false,type_index(p.type),pl};
        }
        out.returns=layout.returns;
        if(layout.returns.size()>1){why="multi-return";reject();}
        out.result=layout.returns.empty()?Kind::Void:declared_kind(layout.returns[0]);if(out.result==Kind::Bad)reject();
        bool reachable=true;
        for(pc=0;pc<ins.size();++pc){
            const auto& op=ins[pc];
            if(is_target[pc]){
                if(reachable)arrive(pc);
                else if(auto f=labels.find(pc);f!=labels.end()){stack.clear();for(const auto& e:f->second)push(e);reachable=true;}
                placed[pc]=out.code.size();
            }
            // Scope and iterator structure is lexical: track it on unreachable paths too.
            if(op.op==Op::EnterScope){scopes.emplace_back();continue;}
            if(op.op==Op::LeaveScope){if(scopes.size()<2)reject();scopes.pop_back();continue;}
            if(op.op==Op::Unwind)continue;
            if(op.op==Op::IterEnd){if(iterators.empty())reject();iterators.pop_back();continue;}
            if(!reachable){
                if(op.op==Op::IterNext)reject();
                if(op.op==Op::RangeInit||op.op==Op::SliceInit)iterators.push_back({true,0,0});
                continue;
            }
            // Mode 3 (pinned until consumed) only matters when something mutates the waiting
            // struct in place; translated code has no field/mutating-call writes, so it reads
            // as a plain load. Modes 1/2 are write paths: only a Load feeding LocateIndex.
            const auto mode=write_mode[pc];
            if((op.op==Op::Member||op.op==Op::Index)&&mode&&mode!=3)reject();
            if(op.op==Op::Load&&mode&&mode!=3&&!find(op.text))reject();
            switch(op.op){
            case Op::Constant:{
                const auto& v=op.constant;
                if(v.data.index()==0){push(Entry{Kind::Void,0});break;}
                auto k=kind_of(v);
                if(k==Kind::Bad){push(Entry{Kind::Any,value_constant(v)});break;}
                RegisterValue r{};unbox(v,k,r);push(Entry{k,constant(r)});break;}
            case Op::Load:{
                if(auto local=find(op.text)){
                    if(local->kind!=Kind::Any){push(Entry{local->kind,local->reg});break;}
                    const auto dst=T(stack.size());emit({R::VLoad,Kind::Any,fa|fb,fa|fb,dst,local->reg,0,0,snapshot_load[pc]?1u:0u});
                    Entry e{Kind::Any,dst};e.write_root=mode&&mode!=3;e.plain=local->plain;push(std::move(e));break;}
                auto binding=global(op.text);if(!binding)reject();
                if(auto c=cget_if<Callable>(&binding->value.data)){
                    if(c->extra)reject();
                    if(c->function){push(Entry{Kind::Function,0,c->function});break;}
                    if(c->builtin.empty())reject();
                    Entry e{Kind::Builtin,0};e.builtin=c->builtin.str();push(std::move(e));break;
                }
                out.globals.push_back(binding);const auto dst=T(stack.size());
                emit({R::VLoadGlobal,Kind::Any,fa,fa,dst,0,0,0,static_cast<std::uint32_t>(out.globals.size()-1)});push(Entry{Kind::Any,dst});break;}
            case Op::Bind:{
                auto v=pop();if(!data(v.kind))reject();
                if(scopes.back().contains(op.text))reject();
                const bool contextual=!op.contextual.empty()&&op.contextual[0];
                const Kind declared=op.type.empty()?Kind::Bad:declared_kind(op.type);
                Kind k=op.type.empty()?(scalar(v.kind)?v.kind:Kind::Any):declared;if(k==Kind::Bad)reject();
                auto reg=new_register(k);
                std::uint32_t type=op.type.empty()?(scalar(k)?type_index(std::string(k==Kind::Int?"int":k==Kind::Float?"float":"bool")):0):type_index(op.type);
                const PlainRecordLayout* pl=nullptr;
                if(k==Kind::Any)pl=op.type.empty()?v.plain:plain_layout_of(op.type);
                if(scalar(k)&&k==v.kind)emit({R::Mov,k,fa|fb,0,reg,v.reg});
                else if(k==Kind::Float&&v.kind==Kind::Int&&contextual)emit({R::IntToFloat,k,fa|fb,0,reg,v.reg});
                else if(k==Kind::Any&&v.kind==Kind::Any&&v.plain&&(op.type.empty()||op.type==v.plain->name))emit({R::PlainBind,k,fa|fb,fa|fb,reg,v.reg,0,0,(static_cast<std::uint32_t>(v.kind)<<8)|(op.flag?1u:0u)|(contextual?2u:0u)});
                else emit({R::VBind,k,fa|fb,static_cast<std::uint8_t>(file(k,fa)|file(v.kind,fb)),reg,v.reg,0,0,(static_cast<std::uint32_t>(v.kind)<<8)|(op.flag?1u:0u)|(contextual?2u:0u)});
                scopes.back()[op.text]=Local{reg,k,op.flag,type,pl};break;}
            case Op::LocateIndex:{
                auto index=pop(),v=pop();if(!data(v.kind)||!data(index.kind))reject();
                const auto slot=locations++;
                emit({R::VLocateIndex,v.kind,fb|fc,static_cast<std::uint8_t>(file(v.kind,fb)|file(index.kind,fc)),slot,v.reg,index.reg,0,kinds_bits(v.kind,index.kind,false)});
                push(Entry{Kind::Location,slot});break;}
            case Op::LocateName:{
                auto local=find(op.text);if(!local)reject();
                Entry e{Kind::Target,local->reg};e.target_kind=local->kind;e.target_mutable=local->mutable_binding;e.target_type=local->type;push(std::move(e));break;}
            case Op::Store:{
                auto v=pop();auto target=pop();
                if(target.kind==Kind::Location){
                    if(!data(v.kind))reject();const auto dst=T(stack.size());
                    emit({R::VStoreLocation,v.kind,fa|fb,static_cast<std::uint8_t>(fa|file(v.kind,fb)),dst,v.reg,target.reg});
                    push(Entry{Kind::Any,dst});break;}
                if(target.kind!=Kind::Target||!target.target_mutable||!data(v.kind))reject();
                const auto reg=target.reg;const Kind k=target.target_kind;
                const bool compound=op.text!="=";
                if(compound&&(op.text.size()<2||op.text.back()!='='))reject();
                detach(reg,k==Kind::Any);
                if(scalar(k)&&scalar(v.kind)&&(!compound?(v.kind==k||(k==Kind::Float&&v.kind==Kind::Int&&op.flag)):true)){
                    if(!compound){emit({v.kind==k?R::Mov:R::IntToFloat,k,fa|fb,0,reg,v.reg});}
                    else{Kind result;binary(std::string_view(op.text).substr(0,op.text.size()-1),op.flag,reg,Entry{k,reg},v,result);if(result!=k)reject();}
                }else{
                    if(!target.target_type)reject();
                    emit({R::VStore,k,fa|fb,static_cast<std::uint8_t>(file(k,fa)|file(v.kind,fb)),reg,v.reg,0,0,(target.target_type<<16)|(static_cast<std::uint32_t>(v.kind)<<8)|(compound?1u:0u)});
                }
                push(Entry{k,reg});break;}
            case Op::Binary:{
                auto r=pop();auto l=pop();if(!data(l.kind)||!data(r.kind))reject();
                const auto dst=T(stack.size());
                if(scalar(l.kind)&&scalar(r.kind)){Kind k;binary(op.text,op.flag,dst,l,r,k);push(Entry{k,dst});break;}
                emit({R::VBinary,Kind::Any,fa|fb|fc,static_cast<std::uint8_t>(fa|file(l.kind,fb)|file(r.kind,fc)),dst,l.reg,r.reg,0,kinds_bits(l.kind,r.kind,op.flag)});
                push(Entry{Kind::Any,dst});break;}
            case Op::Unary:{
                auto v=pop();if(!data(v.kind))reject();const auto dst=T(stack.size());
                if(v.kind==Kind::Any){emit({R::VUnary,Kind::Any,fa|fb,fa|fb,dst,v.reg});push(Entry{Kind::Any,dst});break;}
                const Kind general=general_unary(op.text,v.kind);if(general==Kind::Bad)reject();
                Ins i{R::Unary,general,fa|fb,0,dst,v.reg,0,0,static_cast<std::uint32_t>(v.kind)<<24};
                if(op.text=="!"&&v.kind==Kind::Bool&&general==Kind::Bool)i.op=R::NotB;
                else if(op.text=="-"&&v.kind==Kind::Int&&general==Kind::Int)i.op=R::NegI;
                else if(op.text=="-"&&v.kind==Kind::Float&&general==Kind::Float)i.op=R::NegF;
                emit(i);push(Entry{general,dst});break;}
            case Op::Pop:{
                auto v=pop();if(v.kind==Kind::Function||v.kind==Kind::Builtin||v.kind==Kind::Target)reject();
                if(v.kind==Kind::Any)emit({R::VCheck,Kind::Any,fa,fa,v.reg});break;}
            case Op::Jump:arrive(op.target);emit({R::Jump});branch_to(op.target);reachable=false;break;
            case Op::JumpFalse:case Op::JumpTrue:{
                auto v=pop();if(v.kind!=Kind::Bool&&v.kind!=Kind::Any)reject();
                arrive(op.target);
                if(v.kind==Kind::Bool)emit({op.op==Op::JumpFalse?R::JumpFalse:R::JumpTrue,Kind::Bool,fa,0,v.reg});
                else emit({op.op==Op::JumpFalse?R::VJumpFalse:R::VJumpTrue,Kind::Any,fa,fa,v.reg});
                branch_to(op.target);break;}
            case Op::RangeInit:{
                auto step=pop(),end=pop(),start=pop();
                if(start.kind!=Kind::Int||end.kind!=Kind::Int||step.kind!=Kind::Int)reject();
                std::uint16_t base=new_local();new_local();new_local();new_local(); // current, end, step, done
                emit({R::RangeInit,op.flag?Kind::Bool:Kind::Void,fa|fb|fc|fd,0,base,start.reg,end.reg,step.reg});
                iterators.push_back({true,base,0});break;}
            case Op::SliceInit:{
                auto v=pop();if(!data(v.kind))reject();
                std::uint16_t base=new_local();new_local();new_local(); // index, done, map
                const auto value=new_value();
                emit({R::VSliceInit,v.kind,fa|fb|fd,static_cast<std::uint8_t>(fa|file(v.kind,fb)),value,v.reg,0,base});
                iterators.push_back({false,base,value});break;}
            case Op::IterNext:{
                if(iterators.empty())reject();
                const auto it=iterators.back();
                arrive(op.target);
                if(it.range){
                    if(op.names.size()!=1)reject();
                    const auto item=new_local();
                    Kind inclusive=Kind::Void;for(auto r=out.code.rbegin();r!=out.code.rend();++r)if(r->op==R::RangeInit&&r->a==it.base){inclusive=r->x;break;}
                    emit({R::IterNext,inclusive,fa|fb,0,it.base,item});branch_to(op.target);
                    scopes.emplace_back();scopes.back()[op.names[0]]=Local{item,Kind::Int,false,type_index("int")};break;
                }
                if(op.names.empty()||op.names.size()>2)reject();
                const bool keyed=op.names.size()==2;
                const auto key=keyed?new_value():std::uint16_t(0);const auto item=new_value();
                emit({R::VIterNext,keyed?Kind::Bool:Kind::Void,static_cast<std::uint8_t>(fa|fc|fd|(keyed?fb:0)),static_cast<std::uint8_t>(fa|fc|(keyed?fb:0)),it.value,key,item,it.base});
                branch_to(op.target);
                scopes.emplace_back();
                if(keyed)scopes.back()[op.names[0]]=Local{key,Kind::Any,false,0};
                scopes.back()[op.names.back()]=Local{item,Kind::Any,false,0};break;}
            case Op::Member:{
                auto v=pop();if(!data(v.kind))reject();const auto dst=T(stack.size());
                if(v.kind==Kind::Any&&!out.code.empty()&&out.code.back().op==R::VLoad&&out.code.back().a==v.reg&&(v.reg&temp_tag)&&!is_target[pc]&&write_mode[pc]==0&&pc>0&&write_mode[pc-1]==0){
                    v.reg=out.code.back().b;out.code.pop_back();out.origin.pop_back(); // read the local in place
                }
                if(v.kind==Kind::Any&&v.plain){
                    const auto& fields=v.plain->fields;
                    auto found=std::lower_bound(fields.begin(),fields.end(),op.text,[](const auto& f,const auto& n){return f.name<n;});
                    if(found!=fields.end()&&found->name==op.text&&!found->child&&(found->tag==1||found->tag==2||found->tag==3)){
                        const Kind fk=found->tag==1?Kind::Bool:found->tag==2?Kind::Int:Kind::Float;
                        const std::uint32_t idx=static_cast<std::uint32_t>(out.plain_fields.size());
                        out.plain_fields.push_back({v.plain,found->offset});
                        emit({R::PlainField,fk,fa|fb,fb,dst,v.reg,0,0,idx});
                        push(Entry{fk,dst});break;
                    }
                }
                emit({R::VMember,v.kind,fa|fb,static_cast<std::uint8_t>(fa|file(v.kind,fb)),dst,v.reg});push(Entry{Kind::Any,dst});break;}
            case Op::Index:{
                auto index=pop(),v=pop();if(!data(v.kind)||!data(index.kind))reject();const auto dst=T(stack.size());
                emit({R::VIndex,Kind::Any,fa|fb|fc,static_cast<std::uint8_t>(fa|file(v.kind,fb)|file(index.kind,fc)),dst,v.reg,index.reg,0,kinds_bits(v.kind,index.kind,false)});
                push(Entry{Kind::Any,dst});break;}
            case Op::CheckIndex:case Op::CheckSlice:{
                if(stack.empty()||!data(stack.back().kind))reject();const auto& v=stack.back();
                emit({op.op==Op::CheckIndex?R::VCheckIndex:R::VCheckSlice,v.kind,fa,file(v.kind,fa),v.reg});break;}
            case Op::Propagate:{
                if(out.result!=Kind::Any)reject();
                auto v=pop();if(!data(v.kind))reject();const auto dst=T(stack.size());
                emit({R::VPropagate,v.kind,fa|fb,static_cast<std::uint8_t>(fa|file(v.kind,fb)),dst,v.reg});push(Entry{Kind::Any,dst});break;}
            case Op::MakeArray:{const auto dst=T(stack.size());emit({R::VMakeArray,Kind::Any,fa,fa,dst});push(Entry{Kind::Any,dst});break;}
            case Op::MakeStruct:{
                const auto dst=T(stack.size());
                std::uint32_t plan=0;
                const PlainRecordLayout* pl=nullptr;
                if(!plain_builds.empty()&&plain_builds[pc]){
                    out.plain_builds.push_back(plain_builds[pc]);plan=static_cast<std::uint32_t>(out.plain_builds.size());
                    pl=plain_builds[pc]->get();
                }
                if(plan&&op.text!="std.error.Value"&&op.text!="std.file.File"&&op.text!="std.file.IOFailure"){
                    emit({R::PlainMakeStruct,Kind::Any,fa,fa,dst,0,0,0,plan});
                }else{
                    emit({R::VMakeStruct,Kind::Any,fa,fa,dst,0,0,0,plan});
                }
                Entry e{Kind::Any,dst};e.plain=pl;push(std::move(e));break;}
            case Op::MakeMap:{const auto dst=T(stack.size());emit({R::VMakeMap,Kind::Any,fa,fa,dst});push(Entry{Kind::Any,dst});break;}
            case Op::ArrayAppend:case Op::InitField:{
                auto item=pop();if(!data(item.kind)||stack.empty()||stack.back().kind!=Kind::Any)reject();
                canonical(stack.size()-1); // the literal under construction is a temporary
                if(op.op==Op::InitField&&!plain_initializers.empty()&&plain_initializers[pc]&&stack.back().plain&&scalar(item.kind)){
                    const auto& fields=stack.back().plain->fields;
                    auto found=std::lower_bound(fields.begin(),fields.end(),op.text,[](const auto& f,const auto& n){return f.name<n;});
                    if(found!=fields.end()&&found->name==op.text&&!found->child&&((found->tag==1&&item.kind==Kind::Bool)||(found->tag==2&&item.kind==Kind::Int)||(found->tag==3&&item.kind==Kind::Float))){
                        emit({R::PlainInitField,item.kind,fa|fb,fa,stack.back().reg,item.reg,static_cast<std::uint16_t>(found->offset),0,1u});break;
                    }
                }
                emit({op.op==Op::ArrayAppend?R::VAppend:R::VInitField,item.kind,fa|fb,static_cast<std::uint8_t>(fa|file(item.kind,fb)),stack.back().reg,item.reg,0,0,
                    op.op==Op::InitField&&!plain_initializers.empty()&&plain_initializers[pc]?1u:0u});break;}
            case Op::MapInsert:{
                auto item=pop(),key=pop();if(!data(item.kind)||!data(key.kind)||stack.empty()||stack.back().kind!=Kind::Any)reject();
                canonical(stack.size()-1);
                emit({R::VMapInsert,Kind::Any,fa|fb|fc,static_cast<std::uint8_t>(fa|file(key.kind,fb)|file(item.kind,fc)),stack.back().reg,key.reg,item.reg,0,kinds_bits(key.kind,item.kind,false)});break;}
            case Op::Call:{
                const std::size_t n=op.argument;if(stack.size()<n+1)reject();
                const std::size_t base=stack.size()-n-1;
                auto callee=stack[base];
                if(callee.kind==Kind::Builtin){
                    const auto& info=builtin_info(callee.builtin);
                    if((info.standard&&info.standard->callback)||info.always_suspends||info.suspends_in_task||info.core==CoreBuiltin::task_start||info.core==CoreBuiltin::parallel_map||info.core==CoreBuiltin::task_await||info.core==CoreBuiltin::task_group_begin||info.core==CoreBuiltin::task_group_end)reject();
                    auto try_elide_list_load=[&](std::uint16_t& list_reg){
                        if(!out.code.empty()&&out.code.back().op==R::VLoad&&out.code.back().a==list_reg&&(list_reg&temp_tag)){
                            const std::size_t load_pc=static_cast<std::size_t>(out.origin.back()-ins.data());
                            bool safe=true;
                            for(std::size_t p=load_pc+1;p<=pc;++p)if(is_target[p]){safe=false;break;}
                            if(safe){list_reg=out.code.back().b;out.code.pop_back();out.origin.pop_back();}
                        }
                    };
                    if(callee.builtin=="$std$list$len"&&n==1&&stack[base+1].kind==Kind::Any&&scalar_kind(op.type)==Kind::Int){
                        stack[base+1].write_root=false;
                        auto list_reg=stack[base+1].reg;
                        try_elide_list_load(list_reg);
                        std::vector<Kind> args{Kind::Any};
                        out.builtins.push_back({callee.builtin,&info,std::move(args)});
                        const auto bidx=static_cast<std::uint32_t>(out.builtins.size()-1);
                        emit({R::ListLen,Kind::Int,fa|fb,fb,T(base),list_reg,0,0,bidx});
                        stack.resize(base);push(Entry{Kind::Int,T(base)});break;
                    }
                    const bool fused_unwrap=base>=1&&stack[base-1].kind==Kind::Builtin&&stack[base-1].builtin=="unwrap"
                        &&pc+1<ins.size()&&!is_target[pc+1]&&ins[pc+1].op==Op::Call&&ins[pc+1].argument==1;
                    if(fused_unwrap){
                        const auto& uinfo=builtin_info("unwrap");
                        const auto ukind=scalar_kind(ins[pc+1].type);
                        if(callee.builtin=="$std$list$get"&&n==2&&stack[base+1].kind==Kind::Any&&stack[base+2].kind==Kind::Int&&ukind==Kind::Int){
                            stack[base+1].write_root=false;
                            auto list_reg=stack[base+1].reg;
                            const auto idx_reg=stack[base+2].reg;
                            try_elide_list_load(list_reg);
                            const auto inner_idx=static_cast<std::uint32_t>(out.builtins.size());
                            out.builtins.push_back({callee.builtin,&info,{Kind::Any,Kind::Int}});
                            const auto unwrap_idx=static_cast<std::uint32_t>(out.builtins.size());
                            out.builtins.push_back({"unwrap",&uinfo,{Kind::Any}});
                            const auto fidx=static_cast<std::uint32_t>(out.fused_lists.size());
                            out.fused_lists.push_back({inner_idx,unwrap_idx,&ins[pc+1]});
                            emit({R::ListGetI,Kind::Int,fa|fb|fc,fb,T(base-1),list_reg,idx_reg,0,fidx});
                            stack.resize(base-1);push(Entry{Kind::Int,T(base-1)});++pc;break;
                        }
                        if(callee.builtin=="$std$list$set"&&n==3&&stack[base+1].kind==Kind::Any&&stack[base+2].kind==Kind::Int&&stack[base+3].kind==Kind::Int&&ukind==Kind::Bool){
                            stack[base+1].write_root=false;
                            auto list_reg=stack[base+1].reg;
                            const auto idx_reg=stack[base+2].reg;
                            const auto val_reg=stack[base+3].reg;
                            try_elide_list_load(list_reg);
                            const auto inner_idx=static_cast<std::uint32_t>(out.builtins.size());
                            out.builtins.push_back({callee.builtin,&info,{Kind::Any,Kind::Int,Kind::Int}});
                            const auto unwrap_idx=static_cast<std::uint32_t>(out.builtins.size());
                            out.builtins.push_back({"unwrap",&uinfo,{Kind::Any}});
                            const auto fidx=static_cast<std::uint32_t>(out.fused_lists.size());
                            out.fused_lists.push_back({inner_idx,unwrap_idx,&ins[pc+1]});
                            emit({R::ListSetI,Kind::Bool,fa|fb|fc|fd,fb,T(base-1),list_reg,idx_reg,val_reg,fidx});
                            stack.resize(base-1);push(Entry{Kind::Bool,T(base-1)});++pc;break;
                        }
                        if(callee.builtin=="$std$list$append"&&n==2&&stack[base+1].kind==Kind::Any&&stack[base+2].kind==Kind::Int&&ukind==Kind::Int){
                            stack[base+1].write_root=false;
                            auto list_reg=stack[base+1].reg;
                            const auto val_reg=stack[base+2].reg;
                            try_elide_list_load(list_reg);
                            const auto inner_idx=static_cast<std::uint32_t>(out.builtins.size());
                            out.builtins.push_back({callee.builtin,&info,{Kind::Any,Kind::Int}});
                            const auto unwrap_idx=static_cast<std::uint32_t>(out.builtins.size());
                            out.builtins.push_back({"unwrap",&uinfo,{Kind::Any}});
                            const auto fidx=static_cast<std::uint32_t>(out.fused_lists.size());
                            out.fused_lists.push_back({inner_idx,unwrap_idx,&ins[pc+1]});
                            emit({R::ListAppendI,Kind::Int,fa|fb|fc,fb,T(base-1),list_reg,val_reg,0,fidx});
                            stack.resize(base-1);push(Entry{Kind::Int,T(base-1)});++pc;break;
                        }
                    }
                }
                // A write-mode load lent to a `mut` handle parameter is consumed here.
                for(std::size_t d=base+1;d<stack.size();++d){stack[d].write_root=false;canonical(d);}
                std::vector<Kind> args;for(std::size_t d=base+1;d<stack.size();++d)args.push_back(stack[d].kind);
                Kind result;R call;std::uint32_t index;const PlainRecordLayout* ret_plain=nullptr;
                if(callee.kind==Kind::Function){
                    const auto& l=layout_of(callee.function);
                    if(l.parameters.size()!=n||l.returns.size()>1)reject();
                    result=l.returns.empty()?Kind::Void:declared_kind(l.returns[0]);if(result==Kind::Bad)reject();
                    if(result==Kind::Any&&l.returns.size()==1)ret_plain=plain_layout_of(l.returns[0]);
                    index=static_cast<std::uint32_t>(out.callees.size());out.callees.push_back(callee.function);out.call_arguments.push_back(std::move(args));call=R::Call;
                }else if(callee.kind==Kind::Builtin){
                    const auto& info=builtin_info(callee.builtin);
                    if((info.standard&&info.standard->callback)||info.always_suspends||info.suspends_in_task||info.core==CoreBuiltin::task_start||info.core==CoreBuiltin::parallel_map||info.core==CoreBuiltin::task_await||info.core==CoreBuiltin::task_group_begin||info.core==CoreBuiltin::task_group_end)reject();
                    result=scalar_kind(op.type);if(result==Kind::Bad)result=Kind::Any;
                    out.builtins.push_back({callee.builtin,&info,std::move(args)});index=static_cast<std::uint32_t>(out.builtins.size()-1);call=R::CallBuiltin;
                }else reject();
                emit({call,result,static_cast<std::uint8_t>((result==Kind::Void?0:fa)|fb|fd),static_cast<std::uint8_t>(file(result,fa)|fd),T(base),T(base+1),static_cast<std::uint16_t>(n),T(base+1),index});
                stack.resize(base);Entry re{result,result==Kind::Void?std::uint16_t(0):T(base)};re.plain=ret_plain;push(std::move(re));break;}
            case Op::Return:{
                auto v=pop();
                if(out.result==Kind::Void){if(v.kind!=Kind::Void)reject();emit({R::ReturnVoid});}
                else if(!data(v.kind))reject();
                else if(scalar(out.result)&&v.kind==out.result)emit({R::Return,v.kind,fa,0,v.reg});
                else emit({R::ReturnValue,v.kind,fa,file(v.kind,fa),v.reg});
                reachable=false;break;}
            default:reject();
            }
        }
        if(reachable)reject(); // falling off the end is not verified bytecode
        for(auto [at,target]:fixups){auto f=placed.find(target);if(f==placed.end())reject();out.code[at].t=static_cast<std::uint32_t>(f->second);}
    }
    void finish(){
        const std::uint16_t temps=locals,vtemps=vlocals;
        if(temps+max_depth+out.constants.size()>=0x3fff||vtemps+max_depth>=0x3fff)reject();
        out.constant_base=static_cast<std::uint16_t>(temps+max_depth);
        out.registers=static_cast<std::uint16_t>(out.constant_base+out.constants.size());
        out.values=static_cast<std::uint16_t>(vtemps+max_depth);
        auto map=[&](std::uint16_t r,bool value)->std::uint16_t{
            if(r&temp_tag)return static_cast<std::uint16_t>((value?vtemps:temps)+(r&index_mask));
            if(r&const_tag)return value?r:static_cast<std::uint16_t>(out.constant_base+(r&index_mask)); // Value constants stay pool references
            return r;};
        for(auto& i:out.code){
            const auto temp=[&](std::uint8_t f,std::uint16_t x){if((i.regs&f)&&(i.values&f)&&(x&temp_tag))i.temps|=f;};
            temp(fb,i.b);temp(fc,i.c);
            if(i.regs&fa)i.a=map(i.a,i.values&fa);
            if(i.regs&fb)i.b=map(i.b,i.values&fb);
            if(i.regs&fc)i.c=map(i.c,i.values&fc);
            if(i.regs&fd)i.d=map(i.d,i.values&fd);
        }
        out.caches.resize(out.code.size());out.locations=locations;
        if (native_loops_enabled()) find_native_loops(out.code, out.constant_base, out.native_loops);
    }
};

VirtualMachine::RegisterCode* VirtualMachine::register_code(const Node& root){
    if(auto f=register_codes_.find(&root);f!=register_codes_.end())return f->second.get();
    // Translate root and every callee it reaches; then reject, to a fixpoint, functions
    // whose callees did not translate.
    std::vector<const Node*> work{&root},fresh;
    while(!work.empty()){
        const Node* fn=work.back();work.pop_back();
        if(register_codes_.contains(fn))continue;
        auto body=bytecode_?bytecode_->functions.find(fn):decltype(bytecode_->functions.end()){};
        std::shared_ptr<RegisterCode> code;
        if(bytecode_&&body!=bytecode_->functions.end()&&!model_.nested.contains(fn)){
            const auto& layout=function_layout(*fn);
            if(!layout.external&&!layout.unsafe){
                const auto& slots=code_layout(body->second,fn);
                // A merge of a scalar with a Value retries with that slot boxed on every path.
                std::set<std::pair<std::size_t,std::size_t>> boxed;
                for(int attempt=0;;++attempt){
                    code=std::make_shared<RegisterCode>();code->function=fn;
                    RegisterTranslator t{body->second,*code,[this](const std::string& name)->Binding*{
                        for(auto env=global_.get();env;env=env->parent.get())if(auto b=env->own(name))return b;return nullptr;},
                        [this](const Node* callee)->const FunctionLayout&{return function_layout(*callee);},
                        [this](const std::string& type)->const PlainRecordLayout*{auto* p=scalar_record_layout(type);return (p&&*p)?p->get():nullptr;},
                        slots.write_mode,slots.snapshot_load,slots.plain_builds,slots.plain_initializers,boxed};
                    try{t.run(layout);t.finish();break;}
                    catch(const RegisterTranslator::Retry&){if(attempt<1024)continue;code.reset();break;}
                    catch(const RegisterTranslator::Reject&){code.reset();break;}
                }
            }
        }
        register_codes_[fn]=code;fresh.push_back(fn);
        if(code)for(auto callee:code->callees)if(!register_codes_.contains(callee))work.push_back(callee);
    }
    for(bool changed=true;changed;){
        changed=false;
        for(auto fn:fresh){
            auto& code=register_codes_[fn];if(!code)continue;
            bool ok=true;code->callee_code.assign(code->callees.size(),nullptr);
            for(std::size_t i=0;i<code->callees.size();++i){
                auto f=register_codes_.find(code->callees[i]);
                auto* callee=f==register_codes_.end()?nullptr:f->second.get();
                if(!callee){ok=false;break;}
                code->callee_code[i]=callee;
            }
            if(ok){code->scalar_calls.assign(code->callees.size(),false);
                for(std::size_t i=0;i<code->callees.size();++i){bool plain=true;const auto& kinds=code->call_arguments[i];
                    for(std::size_t k=0;k<kinds.size();++k)if(!scalar(kinds[k])||code->callee_code[i]->parameter_kinds[k]!=kinds[k]||code->callee_code[i]->parameter_mut[k])plain=false;
                    code->scalar_calls[i]=plain;}}
            if(!ok){code.reset();changed=true;}
        }
    }
    for(auto fn:fresh)if(auto& code=register_codes_[fn]){register_max_=std::max<std::size_t>(register_max_,code->registers);value_max_=std::max<std::size_t>(value_max_,code->values);}
    return register_codes_[&root].get();
}

namespace {
// enter_function's treatment of one argument for a non-`mut` parameter: the argument
// list's own copy loses a pin path, then the parameter value is a read-only copy of it.
Value parameter_value(Value arg,const std::string& type,const SourceSpan& span,bool contextual){
    if(const auto* plain=cget_if<PlainRecord>(&arg.data);
       plain&&plain->layout->depth<=128&&plain->layout->name==type)
        return read_only(std::move(arg));
    if(auto h=hua::get_if<StructValue>(&arg.data);h&&h->path)h->path.reset();
    auto v=enforce_type(copy_value(arg),type,span,contextual);
    return read_only(std::move(v));
}

template <class RegCode>
std::optional<MethodModuleIR> lower_register_graph_to_method_ir(const RegCode& root, std::uint32_t init_steps) {
    // Collect closed call graph starting at root.
    std::vector<const RegCode*> fns;
    std::unordered_map<const RegCode*, std::uint32_t> fn_index;
    std::vector<const RegCode*> work{&root};
    while (!work.empty()) {
        const RegCode* cur = work.back();
        work.pop_back();
        if (fn_index.contains(cur)) continue;
        if (fns.size() >= 256) return std::nullopt;
        const auto idx = static_cast<std::uint32_t>(fns.size());
        fn_index[cur] = idx;
        fns.push_back(cur);
        for (const auto* callee : cur->callee_code) {
            if (!callee) return std::nullopt;
            if (!fn_index.contains(callee)) work.push_back(callee);
        }
    }

    MethodModuleIR ir;
    ir.entry_fn = 0;
    ir.init_steps = init_steps;

    std::unordered_map<std::string, std::uint32_t> str_pool;
    auto intern = [&](const std::string& s) -> std::uint32_t {
        if (auto it = str_pool.find(s); it != str_pool.end()) return it->second;
        const auto id = static_cast<std::uint32_t>(ir.strings.size());
        ir.strings.push_back(s);
        str_pool.emplace(s, id);
        return id;
    };

    std::unordered_map<std::string, std::uint32_t> rodata_pool;
    auto intern_rodata = [&](const std::string& s) -> std::uint32_t {
        if (auto it = rodata_pool.find(s); it != rodata_pool.end()) return it->second;
        const auto id = static_cast<std::uint32_t>(ir.rodata_strings.size());
        ir.rodata_strings.push_back(s);
        rodata_pool.emplace(s, id);
        return id;
    };

    ir.functions.resize(fns.size());
    for (std::size_t fi = 0; fi < fns.size(); ++fi) {
        const RegCode& c = *fns[fi];
        if (c.parameter_kinds.size() > 6 || c.constant_base > 256 || c.code.empty()) return std::nullopt;
        for (std::size_t p = 0; p < c.parameter_kinds.size(); ++p) {
            if (c.parameter_mut[p]) return std::nullopt;
            if (c.parameter_kinds[p] != Kind::Int && c.parameter_kinds[p] != Kind::Bool) return std::nullopt;
        }
        if (c.result != Kind::Void && c.result != Kind::Int && c.result != Kind::Bool) return std::nullopt;

        MethodFnIR fn;
        fn.name_id = intern(c.function ? c.function->text : "");
        fn.param_count = static_cast<std::uint16_t>(c.parameter_kinds.size());
        fn.local_count = c.constant_base;
        fn.result_kind = c.result == Kind::Void ? 0 : (c.result == Kind::Int ? 1 : 2);
        fn.constants.reserve(c.constants.size());
        for (const auto& cv : c.constants) fn.constants.push_back(cv.i);

        // Track constant strings moved into value temps for print("...") and discarded print results.
        std::vector<std::optional<std::uint32_t>> v_const_str(c.values);
        std::vector<bool> v_discard_ok(c.values, false);

        fn.code.reserve(c.code.size());
        for (std::size_t pc = 0; pc < c.code.size(); ++pc) {
            const Ins& i = c.code[pc];
            const SourceSpan& sp = c.span(pc);
            MethodIns mi{};
            mi.a = i.a; mi.b = i.b; mi.c = i.c; mi.d = i.d;
            mi.target = i.t;
            mi.file_id = intern(sp.file_id);
            mi.line = static_cast<std::uint32_t>(sp.line);
            mi.col = static_cast<std::uint32_t>(sp.column);
            mi.start_offset = static_cast<std::uint32_t>(sp.start_offset);
            mi.end_offset = static_cast<std::uint32_t>(sp.end_offset);

            switch (i.op) {
            case R::Mov:
                if (i.values || (i.x != Kind::Int && i.x != Kind::Bool)) return std::nullopt;
                mi.op = MethodOp::Mov; break;
            case R::AddI: mi.op = MethodOp::AddI; break;
            case R::SubI: mi.op = MethodOp::SubI; break;
            case R::MulI: mi.op = MethodOp::MulI; break;
            case R::FloorDivI: mi.op = MethodOp::FloorDivI; break;
            case R::ModI: mi.op = MethodOp::ModI; break;
            case R::BitAndI: mi.op = MethodOp::BitAndI; break;
            case R::BitOrI: mi.op = MethodOp::BitOrI; break;
            case R::BitXorI: mi.op = MethodOp::BitXorI; break;
            case R::ShlI: mi.op = MethodOp::ShlI; break;
            case R::ShrI: mi.op = MethodOp::ShrI; break;
            case R::LtI: mi.op = MethodOp::LtI; break;
            case R::LeI: mi.op = MethodOp::LeI; break;
            case R::GtI: mi.op = MethodOp::GtI; break;
            case R::GeI: mi.op = MethodOp::GeI; break;
            case R::EqI: mi.op = MethodOp::EqI; break;
            case R::NeI: mi.op = MethodOp::NeI; break;
            case R::EqB: mi.op = MethodOp::EqB; break;
            case R::NeB: mi.op = MethodOp::NeB; break;
            case R::NotB: mi.op = MethodOp::NotB; break;
            case R::NegI: mi.op = MethodOp::NegI; break;
            case R::Jump: mi.op = MethodOp::Jump; break;
            case R::JumpFalse: mi.op = MethodOp::JumpFalse; break;
            case R::JumpTrue: mi.op = MethodOp::JumpTrue; break;
            case R::RangeInit: mi.op = MethodOp::RangeInit; break;
            case R::IterNext:
                mi.op = MethodOp::IterNext;
                mi.flag = (i.x == Kind::Bool);
                break;
            case R::Call: {
                if (i.t >= c.callee_code.size() || !c.scalar_calls[i.t]) return std::nullopt;
                const auto* callee = c.callee_code[i.t];
                auto it = fn_index.find(callee);
                if (it == fn_index.end()) return std::nullopt;
                if (i.x != Kind::Void && i.x != Kind::Int && i.x != Kind::Bool) return std::nullopt;
                mi.op = MethodOp::Call;
                mi.target = it->second;
                mi.has_result = (i.x != Kind::Void);
                break;
            }
            case R::VMov: {
                if ((i.b & const_tag) && i.a < c.values) {
                    const auto& vc = c.value_constants[i.b & index_mask];
                    if (const auto* s = hua::string_data(&vc.data)) {
                        v_const_str[i.a] = intern_rodata(*s);
                        v_discard_ok[i.a] = false;
                        mi.op = MethodOp::Nop;
                        break;
                    }
                }
                return std::nullopt;
            }
            case R::VCheck:
                if (i.a < c.values && v_discard_ok[i.a]) {
                    mi.op = MethodOp::Nop;
                    break;
                }
                return std::nullopt;
            case R::CallBuiltin: {
                const auto& b = c.builtins[i.t];
                const CoreBuiltin core = b.info ? b.info->core : CoreBuiltin::other;
                if (core == CoreBuiltin::print && i.c == 1 && (i.x == Kind::Void || i.x == Kind::Any)) {
                    if (b.kinds[0] == Kind::Int) {
                        mi.op = MethodOp::PrintI64;
                        mi.b = i.b;
                    } else if (b.kinds[0] == Kind::Bool) {
                        mi.op = MethodOp::PrintBool;
                        mi.b = i.b;
                    } else if (b.kinds[0] == Kind::Any) {
                        std::optional<std::uint32_t> str_id;
                        if (i.d & const_tag) {
                            const auto& vc = c.value_constants[i.d & index_mask];
                            if (const auto* s = hua::string_data(&vc.data)) str_id = intern_rodata(*s);
                        } else if (i.d < c.values) {
                            str_id = v_const_str[i.d];
                        }
                        if (!str_id) return std::nullopt;
                        mi.op = MethodOp::PrintStr;
                        mi.target = *str_id;
                    } else {
                        return std::nullopt;
                    }
                    if (i.x == Kind::Any && i.a < c.values) v_discard_ok[i.a] = true;
                    break;
                }
                if ((b.name == "$std$time$monotonic_ns" || b.name == "std.time.monotonic_ns") && i.c == 0 && i.x == Kind::Int) {
                    mi.op = MethodOp::MonotonicNs;
                    mi.has_result = true;
                    break;
                }
                if (core == CoreBuiltin::abs && i.c == 1 && b.kinds[0] == Kind::Int && i.x == Kind::Int) {
                    mi.op = MethodOp::AbsI;
                    mi.b = i.b;
                    break;
                }
                if (core == CoreBuiltin::min && i.c == 2 && b.kinds[0] == Kind::Int && b.kinds[1] == Kind::Int && i.x == Kind::Int) {
                    mi.op = MethodOp::MinI;
                    mi.b = i.b;
                    mi.c = static_cast<std::uint16_t>(i.b + 1);
                    break;
                }
                if (core == CoreBuiltin::max && i.c == 2 && b.kinds[0] == Kind::Int && b.kinds[1] == Kind::Int && i.x == Kind::Int) {
                    mi.op = MethodOp::MaxI;
                    mi.b = i.b;
                    mi.c = static_cast<std::uint16_t>(i.b + 1);
                    break;
                }
                return std::nullopt;
            }
            case R::Return:
                if (i.values || (i.x != Kind::Int && i.x != Kind::Bool)) return std::nullopt;
                mi.op = MethodOp::Return; break;
            case R::ReturnVoid:
                mi.op = MethodOp::ReturnVoid; break;
            default:
                return std::nullopt;
            }
            fn.code.push_back(mi);
        }
        ir.functions[fi] = std::move(fn);
    }
    return ir;
}
}

std::optional<CompiledMethodImage> VirtualMachine::try_compile_native_module(const Bytecode& bytecode) {
    static const bool disabled = [] {
        const char* v = std::getenv("HUA_NO_METHOD_JIT");
        return v && *v && *v != '0';
    }();
    if (disabled) return std::nullopt;
    // Only allow trivial module initializer (empty, or [Constant nil, Return]).
    const auto& init_ins = bytecode.initializer.instructions;
    if (init_ins.size() == 2) {
        if (init_ins[0].op != Op::Constant || init_ins[0].constant.data.index() != 0 ||
            init_ins[1].op != Op::Return) return std::nullopt;
    } else if (init_ins.size() == 1) {
        if (init_ins[0].op != Op::Return && init_ins[0].op != Op::Pop) return std::nullopt;
    } else if (!init_ins.empty()) {
        return std::nullopt;
    }
    auto main_it = model_.functions.find(entry_name_);
    if (main_it == model_.functions.end() || !main_it->second) return std::nullopt;
    bytecode_ = &bytecode;
    register_codes_.clear();
    code_layouts_.clear();
    function_layouts_.clear();
    builtin_layout_ = {};
    auto& initial_layout = code_layout(bytecode.initializer);
    for (const auto& name : builtin_names()) {
        builtin_layout_.add(name);
        builtin_layout_.add(std::string("$core$") + name);
    }
    for (const auto& [name, fn] : model_.functions) {
        if (!model_.nested.contains(fn)) initial_layout.root.add(name);
    }
    auto builtins = managed<Environment>(&builtin_layout_);
    global_ = managed<Environment>(&initial_layout.root);
    global_->parent = builtins;
    for (const auto& name : builtin_names()) {
        builtins->insert(name, Binding{Value(Callable{nullptr, name, {}}), std::string("builtin:") + name, false});
        builtins->insert(std::string("$core$") + name, Binding{Value(Callable{nullptr, name, {}}), std::string("builtin:") + name, false});
    }
    for (const auto& [name, fn] : model_.functions) {
        if (!model_.nested.contains(fn)) global_->insert(name, Binding{Value(Callable{fn, "", {}}), "fn:" + name, false});
    }
    auto* root = register_code(*main_it->second);
    if (!root || !root->parameter_kinds.empty()) return std::nullopt;
    const auto init_steps = static_cast<std::uint32_t>(bytecode.initializer.instructions.size());
    auto ir = lower_register_graph_to_method_ir(*root, init_steps);
    if (!ir) return std::nullopt;
    return compile_method_module(*ir);
}

bool VirtualMachine::register_call(const Callable& callable,const std::vector<Value>& args,const Instruction& site,const FunctionLayout& layout,std::size_t user_calls){
    // HUA_NO_REGISTER_VM=1 keeps every call on the frame path (differential testing).
    static const bool disabled=[]{const char* v=std::getenv("HUA_NO_REGISTER_VM");return v&&*v&&*v!='0';}();
    static const bool method_jit_disabled=[]{const char* v=std::getenv("HUA_NO_METHOD_JIT");return v&&*v&&*v!='0';}();
    if(disabled||(context_&&context_->in_task)||callable.extra||!callable.function||!bytecode_||register_user_base_)return false;
    auto* code=register_code(*callable.function);if(!code)return false;
    if(args.size()!=code->parameter_kinds.size())return false;
    for(std::size_t i=0;i<args.size();++i)if(scalar(code->parameter_kinds[i])&&kind_of(args[i])!=code->parameter_kinds[i])return false;
    (void)layout;

    // Method-level x86_64 fast path for closed scalar call graphs (e.g. recursive/multi-fn programs).
    // Single-loop leaf functions without callees stay on Step 1/2's 2x-unrolled register-allocated NativeLoopSlot.
    if (!method_jit_disabled && !observer_ && (!context_ || !context_->cancellation) &&
        (!code->callees.empty() || code->native_loops.empty())) {
        if (!code->method_jit_attempted) {
            code->method_jit_attempted = true;
            if (auto ir = lower_register_graph_to_method_ir(*code, 0)) {
                if (auto compiled = compile_method_module(*ir)) {
                    code->method_jit = load_method_image(*compiled);
                }
            }
        }
        const auto call_limit = context_ ? context_->execution_limits.calls : default_call_limit;
        bool stack_ready = true;
#ifdef _WIN32
        // Each generated frame has at most 256 eight-byte slots plus its prologue.
        const auto headroom = call_limit > user_calls ? call_limit - user_calls : 0;
        stack_ready = native_stack_available() > 128 * 1024 + std::uint64_t{headroom} * 2112;
#endif
        if (code->method_jit && code->method_jit->valid() && stack_ready) {
            std::int64_t arg_buf[6]{};
            for (std::size_t i = 0; i < args.size(); ++i) {
                RegisterValue rv{};
                unbox(args[i], code->parameter_kinds[i], rv);
                arg_buf[i] = rv.i;
            }
            const std::size_t step_limit = context_ ? context_->execution_limits.steps : std::numeric_limits<std::size_t>::max();
            if (method_trace_.size() < call_limit) method_trace_.resize(call_limit);
            MethodVmCtx mctx{};
            mctx.args = arg_buf;
            mctx.step_limit = static_cast<std::int64_t>(step_limit > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())
                                                         ? std::numeric_limits<std::int64_t>::max() : step_limit);
            mctx.steps_used = static_cast<std::int64_t>(steps_);
            mctx.call_depth = static_cast<std::uint64_t>(user_calls + 1);
            mctx.call_limit = static_cast<std::uint64_t>(call_limit);
            mctx.peak_calls = static_cast<std::uint64_t>(user_calls + 1);
            mctx.trace_cap = call_limit;
            mctx.trace_pcs = method_trace_.data();
            mctx.output = &output_;

            const std::int32_t rc = code->method_jit->execute(mctx);
            const std::size_t ran_steps = static_cast<std::size_t>(mctx.steps_used) - steps_;
            steps_ = static_cast<std::size_t>(mctx.steps_used);
            pending_metric_steps_ += ran_steps;
            if (context_ && context_->execution_metrics) {
                auto& metrics = *context_->execution_metrics;
                ++metrics.method_jit_entries;
                metrics.method_jit_steps += ran_steps;
                metrics.call(static_cast<unsigned>(mctx.peak_calls));
            }
            flush_metrics();
            if (rc != 0) {
                throw code->method_jit->build_trap_diagnostic(mctx, site.span);
            }
            RegisterValue r;
            r.i = mctx.result_out;
            Value value = box(r, code->result);
            if (!frames_.empty()) stack_.emplace_back(std::move(value));
            else completed_ = std::move(value);
            return true;
        }
    }
    const std::size_t limit=context_?context_->execution_limits.calls:default_call_limit;
    const auto initial_frames = std::min<std::size_t>(limit + 2, 128);
    const auto scalar_slots = std::max<std::size_t>(1, initial_frames * register_max_);
    const auto value_slots = std::max<std::size_t>(1, initial_frames * value_max_);
    if(register_file_.size()<scalar_slots)register_file_.resize(scalar_slots);
    if(value_file_.size()<value_slots)value_file_.resize(value_slots);
    RegisterValue* regs=register_file_.data();Value* values=value_file_.data();
    std::size_t s=0,v=0;
    for(std::size_t i=0;i<args.size();++i){
        const Kind k=code->parameter_kinds[i];
        if(code->parameter_mut[i]){if(!writable(args[i]))runtime_error(site.span,"mut parameter requires mutable argument","E4007");values[v++]=enforce_borrow(args[i],code->parameter_types[i],site.span);}
        else if(k==Kind::Any){HUA_PROFILE_CONSTRAINT_SOURCE(argument);values[v++]=parameter_value(args[i],code->parameter_types[i],site.span,i<site.contextual.size()&&site.contextual[i]);}
        else unbox(args[i],k,regs[s++]);
    }
    // A call observer sees the same enter/leave events, with flushed metrics, as frames give.
    if(observer_){flush_metrics();observer_->enter(callable.function,frames_.empty()?nullptr:frames_.back().function,args);}
    register_user_base_=user_calls+1;
    Value result;std::int64_t raw;
    try{raw=run_registers(*code,regs,values,register_file_.size(),value_file_.size(),0,site.span,&result);}
    catch(const Untraced& e){register_user_base_=0;flush_metrics();throw e.error;}
    catch(...){register_user_base_=0;flush_metrics();throw;}
    register_user_base_=0;flush_metrics();
    Value value;
    if(code->result==Kind::Any)value=std::move(result);else{RegisterValue r;r.i=raw;value=box(r,code->result);}
    if(!frames_.empty())stack_.emplace_back(std::move(value));else completed_=std::move(value);
    if(observer_){flush_metrics();observer_->leave(callable.function,frames_.empty()?(completed_?&*completed_:nullptr):hua::get_if<Value>(&stack_.back()));}
    return true;
}

std::int64_t VirtualMachine::run_registers(const RegisterCode& c, RegisterValue* r, Value* v,
                                           std::size_t scalar_slots, std::size_t value_slots, std::size_t depth,
                                           const SourceSpan& site, Value* result){
    for(std::size_t i=0;i<c.constants.size();++i)r[c.constant_base+i]=c.constants[i];
    const Ins* code=c.code.data();std::size_t pc=0;
    const std::size_t step_limit=context_?context_->execution_limits.steps:std::numeric_limits<std::size_t>::max();
    const std::size_t call_limit=context_?context_->execution_limits.calls:default_call_limit;
    unsigned poll=256;
    bool try_native = !c.native_loops.empty() && !observer_ && (!context_ || !context_->cancellation);
    // Value operands: registers, or (const_tag) the function's constant pool.
    auto V=[&](std::uint16_t x)->const Value&{return (x&const_tag)?c.value_constants[x&index_mask]:v[x];};
    auto operand=[&](Kind k,std::uint16_t x)->Value{return k==Kind::Any?V(x):box(r[x],k);};
    // A consumed operand: a stack temporary is moved out (as pop() moves it), others copied.
    auto take=[&](const Ins& i,std::uint8_t f,Kind k,std::uint16_t x)->Value{if(k==Kind::Any&&(i.temps&f))return std::move(v[x]);return operand(k,x);};
    // Scalar general path: binary_value on boxed scalars, unboxed to the static result kind.
    auto general=[&](const Ins& i,std::size_t at){
        const Kind lk=static_cast<Kind>((i.t>>24)&0xf),rk=static_cast<Kind>((i.t>>20)&0xf);const bool flag=(i.t>>28)&1;
        const auto& origin=*c.origin[at];
        const std::string_view text=origin.op==Op::Store?std::string_view(origin.text).substr(0,origin.text.size()-1):std::string_view(origin.text);
        auto out=binary_value(text,box(r[i.b],lk),box(r[i.c],rk),c.span(at),flag);
        if(!unbox(out,i.x,r[i.a]))runtime_error(c.span(at),"register VM result kind mismatch","E8002");
    };
    std::vector<ValueLocation> places; // LocateIndex results waiting for their Store
    auto clear=[&]{for(std::size_t k=0;k<c.values;++k)if(v[k].data.index())v[k]=Value{};};
    // Store a value into a destination of static kind k (scalar register or Value register).
    auto put=[&](Kind k,std::uint16_t dst,Value value,std::size_t at){
        if(k==Kind::Any){v[dst]=std::move(value);return;}
        if(!unbox(value,k,r[dst]))runtime_error(c.span(at),"register VM result kind mismatch","E8002");
    };
    try{
        for(;;){
            const Ins& i=code[pc++];
            ++pending_metric_steps_;
            if(++steps_>step_limit){flush_metrics();throw Untraced{Diagnostic("E4099",c.span(pc-1),"execution step limit exceeded ("+std::to_string(step_limit)+")")};}
            if(--poll==0){poll=256;flush_metrics();try{cancellation_checkpoint(context_,c.span(pc-1));}catch(const Diagnostic& e){throw Untraced{e};}}
            switch(i.op){
            case R::Mov:r[i.a]=r[i.b];break;
            case R::IntToFloat:r[i.a].f=static_cast<double>(r[i.b].i);break;
            case R::AddI:{std::int64_t x;if(__builtin_add_overflow(r[i.b].i,r[i.c].i,&x)){general(i,pc-1);break;}r[i.a].i=x;break;}
            case R::SubI:{std::int64_t x;if(__builtin_sub_overflow(r[i.b].i,r[i.c].i,&x)){general(i,pc-1);break;}r[i.a].i=x;break;}
            case R::MulI:{std::int64_t x;if(__builtin_mul_overflow(r[i.b].i,r[i.c].i,&x)){general(i,pc-1);break;}r[i.a].i=x;break;}
            case R::FloorDivI:case R::ModI:{
                const auto x=r[i.b].i,y=r[i.c].i;
                if(x>=0&&y>0){
                    HUA_PROFILE_COUNT(vm_register_nonnegative_divmod);
                    r[i.a].i=i.op==R::ModI?x%y:x/y;break;
                }
                if(y==0||(x==std::numeric_limits<std::int64_t>::min()&&y==-1)){general(i,pc-1);break;}
                std::int64_t q=x/y,rem=x%y;if(rem&&((rem<0)!=(y<0))){--q;rem+=y;}r[i.a].i=i.op==R::ModI?rem:q;break;}
            case R::BitAndI:HUA_PROFILE_COUNT(vm_register_bitwise_fast);r[i.a].i=r[i.b].i&r[i.c].i;break;
            case R::BitOrI:HUA_PROFILE_COUNT(vm_register_bitwise_fast);r[i.a].i=r[i.b].i|r[i.c].i;break;
            case R::BitXorI:HUA_PROFILE_COUNT(vm_register_bitwise_fast);r[i.a].i=r[i.b].i^r[i.c].i;break;
            case R::ShlI:case R::ShrI:{
                const auto x=r[i.b].i,y=r[i.c].i;
                if(y>=0&&y<64){
                    if(i.op==R::ShrI){
                        HUA_PROFILE_COUNT(vm_register_bitwise_fast);r[i.a].i=x>>y;break;
                    }
                    // Unsigned shift has defined wraparound. The signed round trip
                    // tests the same range as the evaluator's checked doubling.
                    const auto shifted=std::bit_cast<std::int64_t>(static_cast<std::uint64_t>(x)<<y);
                    if((shifted>>y)==x){
                        HUA_PROFILE_COUNT(vm_register_bitwise_fast);r[i.a].i=shifted;break;
                    }
                }
                HUA_PROFILE_COUNT(vm_register_bitwise_fallback);
                general(i,pc-1);break;}
            case R::LtI:r[i.a].i=r[i.b].i<r[i.c].i;break;
            case R::LeI:r[i.a].i=r[i.b].i<=r[i.c].i;break;
            case R::GtI:r[i.a].i=r[i.b].i>r[i.c].i;break;
            case R::GeI:r[i.a].i=r[i.b].i>=r[i.c].i;break;
            case R::EqI:r[i.a].i=r[i.b].i==r[i.c].i;break;
            case R::NeI:r[i.a].i=r[i.b].i!=r[i.c].i;break;
            case R::AddF:{double x=r[i.b].f+r[i.c].f;if(!std::isfinite(x)){general(i,pc-1);break;}r[i.a].f=x;break;}
            case R::SubF:{double x=r[i.b].f-r[i.c].f;if(!std::isfinite(x)){general(i,pc-1);break;}r[i.a].f=x;break;}
            case R::MulF:{double x=r[i.b].f*r[i.c].f;if(!std::isfinite(x)){general(i,pc-1);break;}r[i.a].f=x;break;}
            case R::DivF:{double x=r[i.c].f!=0?r[i.b].f/r[i.c].f:NAN;if(!std::isfinite(x)){general(i,pc-1);break;}r[i.a].f=x;break;}
            case R::LtF:r[i.a].i=r[i.b].f<r[i.c].f;break;
            case R::LeF:r[i.a].i=r[i.b].f<=r[i.c].f;break;
            case R::GtF:r[i.a].i=r[i.b].f>r[i.c].f;break;
            case R::GeF:r[i.a].i=r[i.b].f>=r[i.c].f;break;
            case R::EqF:r[i.a].i=r[i.b].f==r[i.c].f;break;
            case R::NeF:r[i.a].i=r[i.b].f!=r[i.c].f;break;
            case R::EqB:r[i.a].i=(r[i.b].i!=0)==(r[i.c].i!=0);break;
            case R::NeB:r[i.a].i=(r[i.b].i!=0)!=(r[i.c].i!=0);break;
            case R::NotB:r[i.a].i=!r[i.b].i;break;
            case R::NegI:if(r[i.b].i==std::numeric_limits<std::int64_t>::min())goto unary_general;r[i.a].i=-r[i.b].i;break;
            case R::NegF:r[i.a].f=-r[i.b].f;break;
            case R::Binary:general(i,pc-1);break;
            case R::Unary:
            unary_general:{
                auto out=unary_value(c.origin[pc-1]->text,box(r[i.b],static_cast<Kind>((i.t>>24)&0xf)),c.span(pc-1));
                if(!unbox(out,i.x,r[i.a]))runtime_error(c.span(pc-1),"register VM result kind mismatch","E8002");break;}
            case R::Jump: {
                if (try_native && i.t < pc - 1) {
                    const std::size_t edge = pc - 1;
                    for (const auto& slot : c.native_loops) {
                        if (slot.back_edge != edge) continue;
                        if (slot.failed) break;
                        constexpr unsigned hot_loop = 256;
                        if (!slot.compiled && slot.entries < hot_loop && ++slot.entries == hot_loop) {
                            auto plain_fn = [this](const std::string& type) -> const PlainRecordLayout* {
                                auto* p = scalar_record_layout(type);
                                return (p && *p) ? p->get() : nullptr;
                            };
                            slot.compiled = compile_native_loop(c, slot, plain_fn);
                            if (!slot.compiled && slot.return_mode) {
                                slot.return_mode = false;
                                slot.compiled = compile_native_loop(c, slot, plain_fn);
                            }
                            if (!slot.compiled) slot.failed = true;
                        }
                        if (slot.compiled) {
                            const std::size_t user_calls = register_user_base_ + depth;
                            const std::size_t call_headroom = user_calls < call_limit ? (call_limit - user_calls) : 0;
                            auto* metrics = context_ ? context_->execution_metrics.get() : nullptr;
                            if (const auto completed = slot.compiled->resume(r, v, step_limit - steps_, call_headroom, metrics)) {
                                steps_ += completed->steps;
                                pending_metric_steps_ += completed->steps;
                                if (context_ && context_->execution_metrics && slot.compiled->min_call_headroom() > 0) {
                                    context_->execution_metrics->call(static_cast<unsigned>(user_calls + slot.compiled->min_call_headroom()));
                                }
                                if (completed->deopt_commit) {
                                    try_native = false;
                                    break; // resume interpreter at header (pc = i.t)
                                }
                                if (completed->exited_loop) {
                                    pc = slot.back_edge + 1;
                                    goto jump_done;
                                }
                                clear();
                                return completed->value;
                            }
                            try_native = false;
                        }
                        break;
                    }
                }
                pc=i.t;
            jump_done:
                break;
            }
            case R::JumpFalse:if(!r[i.a].i)pc=i.t;break;
            case R::JumpTrue:if(r[i.a].i)pc=i.t;break;
            case R::RangeInit:{
                const auto step=r[i.d].i;
                if(!step)runtime_error(c.span(pc-1),"range step cannot be zero","E4005");
                r[i.a].i=r[i.b].i;r[i.a+1].i=r[i.c].i;r[i.a+2].i=step;r[i.a+3].i=0;break;}
            case R::IterNext:{
                auto& cur=r[i.a].i;const auto end=r[i.a+1].i,step=r[i.a+2].i;auto& done=r[i.a+3].i;const bool inclusive=i.x==Kind::Bool;
                const bool has=!done&&(step>0?(inclusive?cur<=end:cur<end):(inclusive?cur>=end:cur>end));
                if(!has){pc=i.t;break;}
                r[i.b].i=cur;
                if((inclusive&&cur==end)||(step>0&&cur>std::numeric_limits<std::int64_t>::max()-step)||(step<0&&cur<std::numeric_limits<std::int64_t>::min()-step))done=1;
                else cur+=step;
                break;}
            case R::Call:{
                const RegisterCode& callee=*c.callee_code[i.t];const auto& kinds=c.call_arguments[i.t];
                const auto& call=*c.origin[pc-1];
                const std::size_t user_calls=register_user_base_+depth;
                if(user_calls>=call_limit)runtime_error(c.span(pc-1),"function call depth limit exceeded ("+std::to_string(call_limit)+")","E4099");
                if(context_&&context_->execution_metrics)context_->execution_metrics->call(static_cast<unsigned>(user_calls+1));
#ifdef _WIN32
                if(depth>=128 && native_stack_available()<128*1024)
                    runtime_error(call.span,"native stack reserve exhausted","E4099");
#endif
                RegisterValue* next=r+c.registers;
                Value* nextv=v+c.values;
                auto next_scalars = scalar_slots - c.registers;
                auto next_values = value_slots - c.values;
                // Keep live arguments and ValueLocation pointers stable during growth.
                std::vector<RegisterValue> extra_scalars;
                std::vector<Value> extra_values;
                if (next_scalars < callee.registers || next_values < callee.values) [[unlikely]] {
                    next_scalars = std::max<std::size_t>(1, 16 * register_max_);
                    next_values = std::max<std::size_t>(1, 16 * value_max_);
                    extra_scalars.resize(next_scalars);
                    extra_values.resize(next_values);
                    next = extra_scalars.data();
                    nextv = extra_values.data();
                }
                if(c.scalar_calls[i.t]&&!observer_)[[likely]]{
                    static const bool method_jit_disabled=[]{const char* v=std::getenv("HUA_NO_METHOD_JIT");return v&&*v&&*v!='0';}();
                    if (!method_jit_disabled && (!context_ || !context_->cancellation) &&
                        !callee.callees.empty() && i.c <= 6 &&
                        (callee.result == Kind::Void || callee.result == Kind::Int || callee.result == Kind::Bool)) {
                        if (!callee.method_jit_attempted) {
                            callee.method_jit_attempted = true;
                            if (auto ir = lower_register_graph_to_method_ir(callee, 0)) {
                                if (auto compiled = compile_method_module(*ir)) {
                                    callee.method_jit = load_method_image(*compiled);
                                }
                            }
                        }
                        bool stack_ready = true;
#ifdef _WIN32
                        const auto headroom = call_limit > user_calls ? call_limit - user_calls : 0;
                        stack_ready = native_stack_available() > 128 * 1024 + std::uint64_t{headroom} * 2112;
#endif
                        if (callee.method_jit && callee.method_jit->valid() && stack_ready) {
                            std::int64_t arg_buf[6]{};
                            for (std::size_t k = 0; k < i.c; ++k) arg_buf[k] = r[i.b + k].i;
                            if (method_trace_.size() < call_limit) method_trace_.resize(call_limit);
                            MethodVmCtx mctx{};
                            mctx.args = arg_buf;
                            mctx.step_limit = static_cast<std::int64_t>(step_limit > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())
                                                                         ? std::numeric_limits<std::int64_t>::max() : step_limit);
                            mctx.steps_used = static_cast<std::int64_t>(steps_);
                            mctx.call_depth = static_cast<std::uint64_t>(user_calls + 1);
                            mctx.call_limit = static_cast<std::uint64_t>(call_limit);
                            mctx.peak_calls = static_cast<std::uint64_t>(user_calls + 1);
                            mctx.trace_cap = call_limit;
                            mctx.trace_pcs = method_trace_.data();
                            mctx.output = &output_;
                            const std::int32_t rc = callee.method_jit->execute(mctx);
                            const std::size_t ran_steps = static_cast<std::size_t>(mctx.steps_used) - steps_;
                            steps_ = static_cast<std::size_t>(mctx.steps_used);
                            pending_metric_steps_ += ran_steps;
                            if (context_ && context_->execution_metrics) {
                                auto& metrics = *context_->execution_metrics;
                                ++metrics.method_jit_entries;
                                metrics.method_jit_steps += ran_steps;
                                metrics.call(static_cast<unsigned>(mctx.peak_calls));
                            }
                            if (rc != 0) {
                                flush_metrics();
                                auto diag = callee.method_jit->build_trap_diagnostic(mctx, call.span);
                                if (mctx.trap_code == 3) throw Untraced{std::move(diag)};
                                throw diag;
                            }
                            if (i.x != Kind::Any && i.x != Kind::Void) r[i.a].i = mctx.result_out;
                            break;
                        }
                    }
                    for(std::size_t k=0;k<i.c;++k)next[k]=r[i.b+k];
                    const auto raw=run_registers(callee,next,nextv,next_scalars,next_values,depth+1,call.span,i.x==Kind::Any?&v[i.a]:nullptr);
                    if(i.x!=Kind::Any&&i.x!=Kind::Void)r[i.a].i=raw;
                    break;}
                // Arguments leave the operand stack (pop's check), then convert as enter_function does.
                for(std::size_t k=0;k<i.c;++k)if(kinds[k]==Kind::Any)popped(v[i.d+k],c.span(pc-1));
                // Each argument is a consumed temporary: taken out of its register (as pop moves it).
                std::vector<Value> observed;
                if(observer_)[[unlikely]]for(std::size_t k=0;k<i.c;++k)observed.push_back(operand(kinds[k],kinds[k]==Kind::Any?i.d+k:i.b+k));
                auto argument=[&](std::size_t k)->Value{return kinds[k]==Kind::Any?std::move(v[i.d+k]):box(r[i.b+k],kinds[k]);};
                std::size_t s=0,w=0;
                for(std::size_t k=0;k<i.c;++k){
                    const Kind pk=callee.parameter_kinds[k],ak=kinds[k];
                    if(scalar(pk)&&pk==ak){next[s++]=r[i.b+k];continue;}
                    if(callee.parameter_mut[k]){Value arg=argument(k);if(!writable(arg))runtime_error(call.span,"mut parameter requires mutable argument","E4007");nextv[w++]=enforce_borrow(std::move(arg),callee.parameter_types[k],call.span);continue;}
                    HUA_PROFILE_CONSTRAINT_SOURCE(argument);
                    const bool contextual=k<call.contextual.size()&&call.contextual[k];
                    if(pk==Kind::Any)nextv[w++]=parameter_value(argument(k),callee.parameter_types[k],call.span,contextual);
                    else{const Value given=argument(k);auto converted=enforce_type(copy_value(given),callee.parameter_types[k],call.span,contextual);if(!unbox(converted,pk,next[s++]))runtime_error(call.span,"register VM result kind mismatch","E8002");}
                }
                Value out;std::int64_t raw;
                if(observer_)[[unlikely]]{
                    flush_metrics();observer_->enter(callee.function,c.function,observed);
                    raw=run_registers(callee,next,nextv,next_scalars,next_values,depth+1,call.span,&out);
                    Value shown;if(callee.result==Kind::Any)shown=out;else{RegisterValue x;x.i=raw;shown=box(x,callee.result);}
                    flush_metrics();observer_->leave(callee.function,&shown);
                }else raw=run_registers(callee,next,nextv,next_scalars,next_values,depth+1,call.span,&out);
                if(i.x==Kind::Any)v[i.a]=std::move(out);else if(i.x!=Kind::Void)r[i.a].i=raw;
                break;}
            case R::ListLen:{
                const auto& src=V(i.b);
                if(auto* lv=hua::get_if<ListValue>(&src.data);lv&&lv->data)[[likely]]{
                    HUA_PROFILE_COUNT(vm_list_len_fast);r[i.a].i=static_cast<std::int64_t>(lv->data->size());break;
                }
                register_list_fallback(c,pc-1,r,v);break;}
            case R::ListGetI:{
                const auto& src=V(i.b);const auto idx=r[i.c].i;
                if(auto* lv=hua::get_if<ListValue>(&src.data);lv&&lv->data&&lv->data->int_storage&&idx>=0&&static_cast<std::size_t>(idx)<lv->data->ints.size())[[likely]]{
                    HUA_PROFILE_COUNT(vm_list_get_fast);r[i.a].i=lv->data->ints[static_cast<std::size_t>(idx)];break;
                }
                register_list_fallback(c,pc-1,r,v);break;}
            case R::ListSetI:{
                const auto& src=V(i.b);const auto idx=r[i.c].i;
                if(auto* lv=hua::get_if<ListValue>(&src.data);lv&&lv->writable&&lv->data&&lv->data->int_storage&&idx>=0&&static_cast<std::size_t>(idx)<lv->data->ints.size())[[likely]]{
                    ++lv->data->revision;
                    lv->data->ints[static_cast<std::size_t>(idx)]=r[i.d].i;HUA_PROFILE_COUNT(vm_list_set_fast);
                    r[i.a].i=1;break;
                }
                register_list_fallback(c,pc-1,r,v);break;}
            case R::ListAppendI:{
                constexpr std::size_t max_list_items=1'000'000;
                const auto& src=V(i.b);
                if(auto* lv=hua::get_if<ListValue>(&src.data);lv&&lv->writable&&lv->data&&lv->data->int_storage&&lv->data->ints.size()<max_list_items)[[likely]]{
                    ++lv->data->revision;
                    lv->data->ints.push_back(r[i.c].i);HUA_PROFILE_COUNT(vm_list_append_fast);
                    r[i.a].i=static_cast<std::int64_t>(lv->data->ints.size());break;
                }
                register_list_fallback(c,pc-1,r,v);break;}
            case R::PlainMakeStruct:{
                HUA_PROFILE_COUNT(vm_plain_record_built);
                v[i.a]=Value(PlainRecord{*c.plain_builds[i.t-1],{},true});break;}
            case R::PlainInitField:{
                if(auto* plain=hua::get_if<PlainRecord>(&v[i.a].data))[[likely]]{
                    plain->cells[i.c]=i.x==Kind::Bool?static_cast<std::uint64_t>(r[i.b].i!=0):std::bit_cast<std::uint64_t>(r[i.b].i);
                    break;
                }
                register_value_op(c,pc-1,r,v,places);break;}
            case R::PlainBind:{
                const auto& op=*c.origin[pc-1];
                if(i.temps&fb){
                    if(auto* p=hua::get_if<PlainRecord>(&v[i.b].data);p&&(op.type.empty()||p->layout->name==op.type))[[likely]]{
                        p->writable=(i.t&1)!=0;
                        v[i.a]=std::move(v[i.b]);break;
                    }
                }
                if(const auto* cp=cget_if<PlainRecord>(&V(i.b).data);cp&&(op.type.empty()||cp->layout->name==op.type))[[likely]]{
                    PlainRecord copy=*cp;
                    copy.writable=(i.t&1)!=0;
                    v[i.a]=Value(std::move(copy));break;
                }
                register_value_op(c,pc-1,r,v,places);break;}
            case R::PlainField:{
                const auto& pf=c.plain_fields[i.t];
                const auto& src=V(i.b);
                if(const auto* p=cget_if<PlainRecord>(&src.data);p&&p->layout.get()==pf.layout)[[likely]]{
                    r[i.a].i=std::bit_cast<std::int64_t>(p->cells[pf.offset]);break;
                }
                register_value_op(c,pc-1,r,v,places);break;}
            case R::Return:{const auto x=r[i.a].i;clear();return x;}
            case R::ReturnVoid:clear();return 0;
            case R::ReturnValue:{
                Value value=operand(i.x,i.a);popped(value,c.span(pc-1));
                const auto* plain=cget_if<PlainRecord>(&value.data);
                if(plain&&c.returns.size()==1&&plain->layout->depth<=128&&plain->layout->name==c.returns.front())
                    value=copy_value(std::move(value));
                else value=enforce_return(copy_value(std::move(value)),c.returns,site,c.origin[pc-1]->flag);
                if(c.result==Kind::Any){*result=std::move(value);clear();return 0;}
                RegisterValue x;if(!unbox(value,c.result,x))runtime_error(c.span(pc-1),"register VM result kind mismatch","E8002");
                clear();return x.i;}
            default:register_value_op(c,pc-1,r,v,places);break;
            case R::VJumpFalse:case R::VJumpTrue:{
                const auto& value=V(i.a);bool condition;
                if(auto b=hua::get_if<bool>(&value.data))condition=*b;else{popped(value,c.span(pc-1));condition=as_bool(value,c.span(pc-1));}
                if(condition==(i.op==R::VJumpTrue))pc=i.t;break;}
            case R::VPropagate:{
                const auto& op=*c.origin[pc-1];const auto& s=op.span;
                Value value=take(i,fb,i.x,i.b);popped(value,s);
                auto rv=cget_if<ResultValue>(&value.data);if(!rv)runtime_error(s,"expected Result","E4003");
                if(rv->ok){v[i.a]=result_payload(value,true,s);break;}
                // Early return of the error, as finish_return/complete_return do it.
                Value out=copy_value(propagated_error(value,s));
                *result=enforce_return(std::move(out),c.returns,site,op.flag);clear();return 0;}
            case R::VIterNext:{
                const auto& op=*c.origin[pc-1];const auto& s=op.span;
                const auto& slice=cget<SliceValue>(v[i.a].data);auto& index=r[i.d].i;auto& done=r[i.d+1].i;const bool map=r[i.d+2].i!=0;
                const bool has=!done&&static_cast<std::uint64_t>(index)<slice.length;
                if(!has){pc=i.t;break;}
                Value item;{auto x=sequence_read(slice,static_cast<std::size_t>(index));item=slice.writable?x:read_only(x);}
                const std::int64_t at=index;
                if(index==std::numeric_limits<std::int64_t>::max())done=1;else ++index;
                Value key(at);
                if(map){auto parts=unpack_multi(item,2,s);key=parts[0];item=op.names.size()==1?key:parts[1];}
                // Loop variables bind read-only, as bind_slot does it.
                auto bound=[&](Value x){const auto kind=value_kind(x);if(kind>=1&&kind<=3)return x;
                    if(hua::holds_alternative<MultiValue>(x.data))runtime_error(s,"multiple values require positional binding","E4003");
                    return read_only(copy_value(std::move(x)));};
                if(i.x==Kind::Bool)v[i.b]=bound(std::move(key));
                v[i.c]=bound(std::move(item));break;}
            }
        }
    }catch(const Diagnostic& error){
        clear();
        auto reported=error.located(c.span(pc-1));
        reported.add_context(site,"called from");
        throw reported;
    }catch(...){clear();throw;}
}

// Non-control Value instructions, out of line so the dispatch loop stays small: each runs
// the frame VM's steps for its bytecode instruction (see the file comment).
void VirtualMachine::register_value_op(const RegisterCode& c,std::size_t at,RegisterValue* r,Value* v,std::vector<ValueLocation>& places){
    const Ins& i=c.code[at];
    auto V=[&](std::uint16_t x)->const Value&{return (x&const_tag)?c.value_constants[x&index_mask]:v[x];};
    auto operand=[&](Kind k,std::uint16_t x)->Value{return k==Kind::Any?V(x):box(r[x],k);};
    auto take=[&](const Ins& i,std::uint8_t f,Kind k,std::uint16_t x)->Value{if(k==Kind::Any&&(i.temps&f))return std::move(v[x]);return operand(k,x);};
    auto put=[&](Kind k,std::uint16_t dst,Value value,std::size_t at){
        if(k==Kind::Any){v[dst]=std::move(value);return;}
        if(!unbox(value,k,r[dst]))runtime_error(c.span(at),"register VM result kind mismatch","E8002");
    };
    switch(i.op){
            case R::CallBuiltin:{
                const auto& b=c.builtins[i.t];const auto& call=*c.origin[at];
                // Arguments are consumed temporaries: moved into a pooled vector, as pop_arguments does.
                ArgumentLease lease(*this);auto& args=lease.values;args.reserve(i.c);
                for(std::size_t k=0;k<i.c;++k){if(b.kinds[k]==Kind::Any){args.push_back(std::move(v[i.d+k]));popped(args.back(),call.span);}else args.push_back(box(r[i.b+k],b.kinds[k]));}
                HUA_PROFILE_COUNT(builtin_calls);
                HUA_PROFILE_BUILTIN(b.name);auto out=invoke_builtin(*b.info,b.name,args,call.span,output_,call.contextual,call.type,context_);
                if(i.x!=Kind::Void)put(i.x,i.a,std::move(out),at);
                break;}
            case R::VMov:v[i.a]=V(i.b);break;
            case R::VLoad:{
                auto& local=v[i.b];
                if(!i.t)if(auto p=cget_if<PlainRecord>(&local.data);p&&p->writable)materialize_record(local);
                v[i.a]=local;break;}
            case R::VLoadGlobal:{auto& value=c.globals[i.t]->value;if(auto p=cget_if<PlainRecord>(&value.data);p&&p->writable)materialize_record(value);v[i.a]=value;break;}
            case R::PlainBind:
            case R::VBind:{
                const auto& op=*c.origin[at];const Kind sk=static_cast<Kind>((i.t>>8)&0xf);
                HUA_PROFILE_CONSTRAINT_SOURCE(binding);
                Value value=take(i,fb,sk,i.b);popped(value,op.span);
                value=enforce_type(std::move(value),op.type,op.span,(i.t&2)!=0);
                const auto kind=value_kind(value);
                if(i.x!=Kind::Any||(kind>=1&&kind<=3)){put(i.x,i.a,std::move(value),at);break;}
                if(hua::holds_alternative<MultiValue>(value.data))runtime_error(op.span,"multiple values require positional binding","E4003");
                value=copy_value(std::move(value));if(!(i.t&1))value=read_only(std::move(value));
                v[i.a]=std::move(value);break;}
            case R::VStore:{
                const auto& op=*c.origin[at];const Kind sk=static_cast<Kind>((i.t>>8)&0xf);const bool compound=i.t&1;
                const auto& type=c.types[(i.t>>16)-1];
                Value value=take(i,fb,sk,i.b);popped(value,op.span);
                if(compound)value=binary_value(std::string_view(op.text).substr(0,op.text.size()-1),operand(i.x,i.a),value,op.span,op.flag);
                value=enforce_type(std::move(value),type,op.span,op.flag||compound);
                put(i.x,i.a,copy_value(value),at);break;}
            case R::VBinary:{
                const auto& op=*c.origin[at];const Kind lk=static_cast<Kind>((i.t>>24)&0xf),rk=static_cast<Kind>((i.t>>20)&0xf);
                Value right=take(i,fc,rk,i.c);popped(right,op.span);Value left=take(i,fb,lk,i.b);popped(left,op.span);
                v[i.a]=binary_value(op.text,left,right,op.span,op.flag);break;}
            case R::VUnary:{const auto& op=*c.origin[at];Value value=take(i,fb,Kind::Any,i.b);popped(value,op.span);v[i.a]=unary_value(op.text,value,op.span);break;}
            case R::VCheck:popped(V(i.a),c.span(at));break;
            case R::PlainField:{
                const auto& op=*c.origin[at];const auto& s=op.span;
                auto finish_field=[&](Value out){put(i.x,i.a,std::move(out),at);};
                if(!(i.temps&fb)&&!(i.b&const_tag)){
                    auto& local=v[i.b];
                    if(local.data.index()==6&&op.text!="len"){
                        auto& object=hua::get<StructValue>(local.data);auto& cache=c.cache(at);
                        if(auto* item=read_field(cache.field,object,op.text)){
                            if(hua::holds_alternative<StructValue>(item->data)||holds<PlainRecord>(item->data)){
                                auto* alias=field(cache.field,object,op.text);retain_record_alias(*alias);item=alias;}
                            if(object.writable&&object.fields_readonly)[[unlikely]]{finish_field(copy_value(read_only(*item)));break;}
                            finish_field(object.writable?*item:read_only(*item));break;}
                    }
                    if(auto p=cget_if<PlainRecord>(&local.data)){
                        if(auto item=read_plain(c.cache(at).field,*p,op.text,true)){finish_field(std::move(*item));break;}
                        if(p->writable)materialize_record(local);
                    }
                }
                Value value=take(i,fb,Kind::Any,i.b);popped(value,s);
                if(auto p=cget_if<PlainRecord>(&value.data)){if(auto item=read_plain(c.cache(at).field,*p,op.text,false)){finish_field(std::move(*item));break;}}
                auto object=materialize_record(value);if(!object)runtime_error(s,"member access requires a struct","E4003");
                auto& cache=c.cache(at);
                if(auto* item=read_field(cache.field,*object,op.text)){
                    if(hua::holds_alternative<StructValue>(item->data)||holds<PlainRecord>(item->data)){
                        auto* alias=field(cache.field,*object,op.text);retain_record_alias(*alias);item=alias;
                    }
                    if(object->writable&&object->fields_readonly)[[unlikely]]{finish_field(copy_value(read_only(*item)));break;}
                    finish_field(object->writable?*item:read_only(*item));break;}
                runtime_error(s,"unknown struct member","E4003");break;}
            case R::VMember:{
                const auto& op=*c.origin[at];const auto& s=op.span;
                // A struct local read in place (the frame VM's Load+Member superinstruction);
                // Scalar PlainRecord fields can be read without materializing the local.
                if(i.x==Kind::Any&&!(i.temps&fb)&&!(i.b&const_tag)){
                    auto& local=v[i.b];
                    if(local.data.index()==6&&op.text!="len"){
                        auto& object=hua::get<StructValue>(local.data);auto& cache=c.cache(at);
                        if(auto* item=read_field(cache.field,object,op.text)){
                            if(hua::holds_alternative<StructValue>(item->data)||holds<PlainRecord>(item->data)){
                                auto* alias=field(cache.field,object,op.text);retain_record_alias(*alias);item=alias;}
                            if(object.writable&&object.fields_readonly)[[unlikely]]{v[i.a]=copy_value(read_only(*item));break;}
                            v[i.a]=object.writable?*item:read_only(*item);break;}
                    }
                    if(auto p=cget_if<PlainRecord>(&local.data)){
                        if(auto item=read_plain(c.cache(at).field,*p,op.text,true)){v[i.a]=std::move(*item);break;}
                        if(p->writable)materialize_record(local);
                    }
                }
                Value value=take(i,fb,i.x,i.b);popped(value,s);
                if(op.text=="len"&&(holds<SliceValue>(value.data)||hua::holds_alternative<MapValue>(value.data)||is_string(value.data))){v[i.a]=aggregate_member(value,op.text,s);break;}
                if(auto p=cget_if<PlainRecord>(&value.data)){if(auto item=read_plain(c.cache(at).field,*p,op.text,false)){v[i.a]=std::move(*item);break;}}
                auto object=materialize_record(value);if(!object)runtime_error(s,"member access requires a struct","E4003");
                auto& cache=c.cache(at);
                if(auto* item=read_field(cache.field,*object,op.text)){
                    if(hua::holds_alternative<StructValue>(item->data)||holds<PlainRecord>(item->data)){
                        auto* alias=field(cache.field,*object,op.text);retain_record_alias(*alias);item=alias;
                    }
                    if(object->writable&&object->fields_readonly)[[unlikely]]{v[i.a]=copy_value(read_only(*item));break;}
                    v[i.a]=object->writable?*item:read_only(*item);break;}
                auto& route=cache.method;
                if(!route.method||route.owner!=object->data->name){
                    auto method=model_.functions.find(object->data->name+"."+op.text);
                    if(method==model_.functions.end())runtime_error(s,"unknown struct member","E4003");
                    if(method->second->span.file_id!=s.file_id && method->second->text.find(" pub")==std::string::npos)
                        runtime_error(s,"method is private to its defining module","E5003");
                    auto m=model_.mutating.find(method->first);
                    route.owner=object->data->name;route.method=method->second;route.mutating=m!=model_.mutating.end()&&m->second;
                }
                // A method value that outlives this instruction keeps a live receiver alias.
                if(route.mutating){object->data->no_share=true;if(object->path)object->path->each([](auto& body){body->no_share=true;});}
                v[i.a]=Value(Callable{route.method,"",*object});break;}
            case R::VIndex:{
                const auto& s=c.span(at);const Kind bk=static_cast<Kind>((i.t>>24)&0xf),ik=static_cast<Kind>((i.t>>20)&0xf);
                Value index=take(i,fc,ik,i.c);popped(index,s);Value value=take(i,fb,bk,i.b);popped(value,s);
                v[i.a]=index_value(value,index,s);break;}
            case R::VCheckIndex:{
                Value value=operand(i.x,i.a);
                if(!holds<SliceValue>(value.data)&&!hua::holds_alternative<MapValue>(value.data))runtime_error(c.span(at),"index/slice requires a slice, array or map","E4003");break;}
            case R::VCheckSlice:{
                Value value=operand(i.x,i.a);
                if(!holds<SliceValue>(value.data))runtime_error(c.span(at),"index/slice requires a slice or array","E4003");break;}
            case R::VBox:v[i.a]=box(r[i.b],i.x);break;
            case R::VLocateIndex:{
                const auto& s=c.span(at);const Kind bk=static_cast<Kind>((i.t>>24)&0xf),ik=static_cast<Kind>((i.t>>20)&0xf);
                Value index=take(i,fc,ik,i.c);popped(index,s);Value value=take(i,fb,bk,i.b);popped(value,s);
                if(places.size()<c.locations)places.resize(c.locations);
                auto l=index_location(std::move(value),std::move(index),s);
                if(!l.writable)runtime_error(s,"cannot mutate immutable binding or read-only view","E4007");
                places[i.a]=std::move(l);break;}
            case R::VStoreLocation:{
                const auto& op=*c.origin[at];const auto& s=op.span;
                Value value=take(i,fb,i.x,i.b);popped(value,s);
                auto where=std::move(places[i.c]);places[i.c]=ValueLocation{};
                if(op.text!="=")value=binary_value(std::string_view(op.text).substr(0,op.text.size()-1),location_read(where,s),value,s,op.flag);
                value=enforce_type(std::move(value),where.type,s,op.flag||op.text!="=");location_write(where,value,s);
                v[i.a]=std::move(value);break;}
            case R::VMakeArray:{const auto& op=*c.origin[at];std::string elem=op.type.starts_with("[]")?op.type.substr(2):"";auto storage=managed<std::vector<Value>>();v[i.a]=Value(SliceValue{storage,0,0,true,std::move(elem)});break;}
            case R::VAppend:{
                const auto& op=*c.origin[at];const auto& s=op.span;
                Value item=take(i,fb,i.x,i.b);popped(item,s);item=copy_value(std::move(item));
                auto slice=mget_if<SliceValue>(&v[i.a].data);if(!slice)invalid(s);
                if(slice->element_type.empty())slice->element_type=value_type(item);else item=enforce_type(item,slice->element_type,s,op.flag);
                slice->storage->push_back(std::move(item));slice->contextual.push_back(op.flag);++slice->length;break;}
            case R::VMakeStruct:{
                const auto& op=*c.origin[at];const auto& s=op.span;
                if(op.text=="std.error.Value")runtime_error(s,"standard Error must be constructed through std.error","E4003");
                if(op.text=="std.file.File"||op.text=="std.file.IOFailure")runtime_error(s,"opaque File/IOFailure must be constructed through std.file","E4003");
                if(i.t){
                    HUA_PROFILE_COUNT(vm_plain_record_built);
                    v[i.a]=Value(PlainRecord{*c.plain_builds[i.t-1],{},true});break;
                }
                HUA_PROFILE_COUNT(vm_boxed_record_built);
                auto object=managed<StructData>();object->name=op.text;
                auto [layout,inserted]=enum_layouts_.try_emplace(op.text);
                if(inserted)layout->second=enum_layout(*model_.structures.at(op.text));
                object->enumeration=layout->second;
                if(!object->enumeration){auto [shape,fresh]=record_layouts_.try_emplace(op.text);if(fresh)shape->second=record_layout(*model_.structures.at(op.text));object->fields=RecordFields(shape->second);}
                v[i.a]=Value(StructValue{object,true});break;}
            case R::PlainInitField:
            case R::VInitField:{
                const auto& op=*c.origin[at];const auto& s=op.span;
                Value item=take(i,fb,i.x,i.b);popped(item,s);
                if(i.t)if(auto plain=hua::get_if<PlainRecord>(&v[i.a].data)){
                    init_plain(c.cache(at).field,*plain,op,std::move(item));break;
                }
                auto object=hua::get_if<StructValue>(&v[i.a].data);if(!object)invalid(s);
                auto value=enforce_type(std::move(item),field_type(c.cache(at).field,object->data->name,op.text,s),s,op.flag);
                initialize_field(*object->data,op.text,std::move(value),s);break;}
            case R::VMakeMap:{const auto& op=*c.origin[at];v[i.a]=make_map(op.type,op.span);break;}
            case R::VMapInsert:{
                const auto& op=*c.origin[at];const auto& s=op.span;const Kind kk=static_cast<Kind>((i.t>>24)&0xf),ik=static_cast<Kind>((i.t>>20)&0xf);
                Value item=take(i,fc,ik,i.c);popped(item,s);Value key=take(i,fb,kk,i.b);popped(key,s);
                auto m=hua::get_if<MapValue>(&v[i.a].data);if(!m)invalid(s);map_put(*m,key,std::move(item),s,op.flag);break;}
            case R::VSliceInit:{
                const auto& s=c.span(at);
                Value value=take(i,fb,i.x,i.b);popped(value,s);
                r[i.d].i=0;r[i.d+1].i=0;r[i.d+2].i=0;
                if(auto m=hua::get_if<MapValue>(&value.data)){
                    auto entries=managed<std::vector<Value>>();
                    for(const auto& [k,x]:m->data->entries)entries->push_back(make_multi({hua::visit([](const auto& y){return Value(y);},k),copy_value(m->writable?x:read_only(x))}));
                    v[i.a]=Value(SliceValue{entries,0,entries->size(),false,""});r[i.d+2].i=1;break;}
                if(!holds<SliceValue>(value.data))runtime_error(s,"for requires a slice or range","E4003");
                v[i.a]=std::move(value);break;}
    default:invalid(c.span(at));
    }
}

void VirtualMachine::register_list_fallback(const RegisterCode& c,std::size_t at,RegisterValue* r,Value* v){HUA_PROFILE_COUNT(vm_list_fallback);
    const Ins& i=c.code[at];
    auto V=[&](std::uint16_t x)->const Value&{return (x&const_tag)?c.value_constants[x&index_mask]:v[x];};
    auto take_val=[&](std::uint8_t f,std::uint16_t x)->Value{if(i.temps&f)return std::move(v[x]);return V(x);};
    auto put=[&](Kind k,std::uint16_t dst,Value value){
        if(!unbox(value,k,r[dst]))runtime_error(c.span(at),"register VM result kind mismatch","E8002");
    };
    if(i.op==R::ListLen){
        const auto& b=c.builtins[i.t];const auto& call=*c.origin[at];
        ArgumentLease lease(*this);auto& args=lease.values;args.reserve(1);
        args.push_back(take_val(fb,i.b));popped(args.back(),call.span);
        HUA_PROFILE_COUNT(builtin_calls);
        HUA_PROFILE_BUILTIN(b.name);auto out=invoke_builtin(*b.info,b.name,args,call.span,output_,call.contextual,call.type,context_);
        put(Kind::Int,i.a,std::move(out));return;
    }
    const auto& fl=c.fused_lists[i.t];
    const auto& ib=c.builtins[fl.inner_builtin];
    const auto& ub=c.builtins[fl.unwrap_builtin];
    const auto& icall=*c.origin[at];
    const auto& ucall=*fl.unwrap_origin;
    ArgumentLease lease(*this);auto& args=lease.values;args.reserve(3);
    args.push_back(take_val(fb,i.b));popped(args.back(),icall.span);
    args.push_back(box(r[i.c],Kind::Int));
    if(i.op==R::ListSetI)args.push_back(box(r[i.d],Kind::Int));
    HUA_PROFILE_COUNT(builtin_calls);
    auto res=invoke_builtin(*ib.info,ib.name,args,icall.span,output_,icall.contextual,icall.type,context_);
    args.clear();args.push_back(std::move(res));
    HUA_PROFILE_COUNT(builtin_calls);
    auto out=invoke_builtin(*ub.info,ub.name,args,ucall.span,output_,ucall.contextual,ucall.type,context_);
    put(i.x,i.a,std::move(out));
}
}
