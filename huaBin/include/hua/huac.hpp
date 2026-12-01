#pragma once
// .huac persistent compilation cache (Tier 1: direct relocatable x86_64 native image
// with .text/.rodata/.reloc/.pclntab; Tier 2: validated .huab bytecode cache for
// general multi-module .hua inputs).
#include "hua/archive.hpp"
#include "hua/method_jit.hpp"
#include "hua/module.hpp"
#include "hua/stdlib.hpp"
#include "hua/tasks.hpp"
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace hua {

struct HuacRunResult {
    bool hit{false};
    int  exit_code{0};
};

// Returns true unless disabled by HUA_NO_HUAC=1 or HUA_NO_REGISTER_VM=1.
bool huac_cache_enabled() noexcept;

// Attempts to satisfy `hua run <entry>` directly from the .huac cache.
// - On Tier 1 (Direct Native) hit: loads .text/.rodata/.reloc into CodeArena,
//   executes entry(&ctx), updates ExecutionMetrics, and renders any trap via .pclntab.
//   Returns {hit=true, exit_code}.
// - On Tier 2 (Cached Bytecode) hit: populates `cached_bytecode` and returns {hit=false}
//   so caller runs VirtualMachine::run directly without lex/parse/sema/compile.
// - On miss or corrupt cache: returns {hit=false} with `cached_bytecode` empty.
HuacRunResult try_run_huac(const std::filesystem::path& entry_path,
                           const std::string& profile_tag,
                           const ExecutionLimits& limits,
                           const std::shared_ptr<ExecutionMetrics>& metrics,
                           std::ostream& output,
                           std::ostream& err_output,
                           std::unique_ptr<BytecodeImage>& cached_bytecode);

// Writes a Tier 1 Direct Native .huac cache entry atomically. Never throws.
void write_huac_native(const std::filesystem::path& entry_path,
                       const std::string& profile_tag,
                       const std::vector<std::filesystem::path>& closure_files,
                       const CompiledMethodImage& image,
                       const SourceSpan& entry_span) noexcept;

// Writes a Tier 2 Bytecode-backed .huac cache entry atomically. Never throws.
void write_huac_bytecode(const std::filesystem::path& entry_path,
                         const std::string& profile_tag,
                         const std::vector<std::filesystem::path>& closure_files,
                         const Bytecode& bytecode,
                         const SemanticModel& model,
                         const std::vector<const Source*>& sources) noexcept;

} // namespace hua
