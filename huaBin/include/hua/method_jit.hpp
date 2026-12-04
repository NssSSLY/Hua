#pragma once
// Method-level / whole-module x86_64 compiler with relocatable .text, .rodata,
// .reloc, and .pclntab cold-path diagnostics. Shared by in-process Register VM
// execution and .huac persistent compilation cache.
#include "hua/source.hpp"
#include "hua/runtime_abi.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hua {

struct MethodReloc {
    std::uint32_t text_offset{};
    std::uint32_t symbol_id{};
    std::int32_t  addend{};
};

struct MethodPcLn {
    std::uint32_t pc_offset{};
    std::uint32_t file_id{};
    std::uint32_t line{};
    std::uint32_t col{};
    std::uint32_t fn_id{};
    std::uint32_t start_offset{};
    std::uint32_t end_offset{};
};

enum class MethodOp : std::uint8_t {
    Nop,
    Mov,
    AddI, SubI, MulI, FloorDivI, ModI,
    BitAndI, BitOrI, BitXorI, ShlI, ShrI,
    LtI, LeI, GtI, GeI, EqI, NeI,
    EqB, NeB, NotB, NegI,
    Jump, JumpFalse, JumpTrue,
    RangeInit, IterNext,
    Call,
    PrintI64, PrintBool, PrintStr,
    MonotonicNs,
    AbsI, MinI, MaxI,
    Return, ReturnVoid,
};

struct MethodIns {
    MethodOp op{MethodOp::Mov};
    bool has_result{false};
    bool flag{false}; // IterNext inclusive
    std::uint16_t a{};
    std::uint16_t b{};
    std::uint16_t c{};
    std::uint16_t d{};
    std::uint32_t target{}; // jump target pc, callee fn index, or rodata string index
    std::uint32_t file_id{};
    std::uint32_t line{};
    std::uint32_t col{};
    std::uint32_t start_offset{};
    std::uint32_t end_offset{};
};

struct MethodFnIR {
    std::uint32_t name_id{};
    std::uint16_t param_count{};
    std::uint16_t local_count{}; // registers [0 .. local_count-1]
    std::uint8_t  result_kind{}; // 0=Void, 1=Int, 2=Bool
    std::vector<std::int64_t> constants; // registers [local_count .. local_count+constants.size()-1]
    std::vector<MethodIns> code;
};

struct MethodModuleIR {
    std::uint32_t entry_fn{};
    std::uint32_t init_steps{};
    std::vector<std::string> strings;        // file names & function names for .pclntab
    std::vector<std::string> rodata_strings; // constant strings for PrintStr
    std::vector<MethodFnIR> functions;
};

struct CompiledMethodImage {
    std::uint32_t entry_offset{};
    std::uint32_t init_steps{};
    std::uint8_t  entry_result_kind{}; // 0=Void, 1=Int, 2=Bool
    std::uint16_t entry_param_count{};
    std::vector<std::uint8_t> text;
    std::vector<std::uint8_t> rodata;
    std::vector<MethodReloc> relocs;
    std::vector<MethodPcLn> pclntab;
    std::vector<std::string> strings;
};

struct LoadedMethodImage {
    void* code_base{};
    std::uint32_t entry_offset{};
    std::uint32_t init_steps{};
    std::uint8_t  entry_result_kind{};
    std::uint16_t entry_param_count{};
    std::vector<std::uint8_t> rodata;
    std::vector<MethodPcLn> pclntab;
    std::vector<std::string> strings;

    LoadedMethodImage() = default;
    LoadedMethodImage(const LoadedMethodImage&) = delete;
    LoadedMethodImage& operator=(const LoadedMethodImage&) = delete;
    LoadedMethodImage(LoadedMethodImage&&) noexcept = default;
    LoadedMethodImage& operator=(LoadedMethodImage&&) noexcept = default;

    bool valid() const noexcept { return code_base != nullptr; }

    // Runs the compiled native entry point. Returns 0 on success, non-zero trap_code on trap.
    std::int32_t execute(MethodVmCtx& ctx) const noexcept;

    // Cold-path: binary-searches pclntab to reconstruct exact Diagnostic + `called from` trace.
    Diagnostic build_trap_diagnostic(const MethodVmCtx& ctx, const SourceSpan& entry_site) const;
};

std::optional<CompiledMethodImage> compile_method_module(const MethodModuleIR& ir);
std::optional<LoadedMethodImage> load_method_image(const CompiledMethodImage& image);

} // namespace hua
