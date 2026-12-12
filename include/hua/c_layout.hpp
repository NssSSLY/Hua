#pragma once
#include "hua/value.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace hua {

struct CStructLayout;

struct CStructField {
    std::string name;
    std::string type;
    std::size_t offset{};
    std::size_t size{};
    std::size_t align{};
    std::shared_ptr<const CStructLayout> nested;
};

struct CStructLayout {
    std::string nominal_name;
    std::vector<CStructField> fields; // Preserves exact source declaration order
    std::size_t size{};
    std::size_t align{1};
    std::uint64_t layout_hash{};
};

// Pure C ABI type layout helper (callable from sema, runtime, and `hua pkg bind cpp`).
// `lookup_struct` resolves nominal struct names to their precomputed `CStructLayout` (if `@repr(C)`).
struct CTypeMetrics {
    std::size_t size{};
    std::size_t align{};
    std::shared_ptr<const CStructLayout> nested;
};

using CStructLookup = const CStructLayout* (*)(const std::string& type_name, void* user_data);

std::optional<CTypeMetrics> compute_c_type_metrics(const std::string& type,
                                                   CStructLookup lookup = nullptr,
                                                   void* user_data = nullptr);

std::shared_ptr<const CStructLayout> compute_c_struct_layout(
    const std::string& nominal_name,
    const std::vector<std::pair<std::string, std::string>>& declared_fields,
    CStructLookup lookup,
    void* user_data,
    std::string* err_reason = nullptr);

// Validate all `@repr(C)` structs in a SemanticModel (field whitelist, non-empty, acyclic)
// and compute their C layouts. Throws `Diagnostic("E3004", ...)` on invalid `@repr(C)` declarations.
std::unordered_map<std::string, std::shared_ptr<const CStructLayout>>
validate_and_compute_model_c_layouts(const std::unordered_map<std::string, const Node*>& structures);

// Extract or compute CStructLayout directly from a live `@repr(C)` StructValue or PlainRecord.
std::shared_ptr<const CStructLayout> c_layout_of_value(const Value& v);

// Pack a `@repr(C)` struct value into raw host C-ABI bytes (zeroing padding bytes).
// If `expected_hash != 0`, verifies `layout->layout_hash == expected_hash`.
bool pack_c_struct_bytes(const Value& v,
                         std::uint64_t expected_hash,
                         void* dst,
                         std::size_t dst_size,
                         std::string& err_out);

// Unpack raw host C-ABI bytes into a fresh `@repr(C)` struct value matching `proto`'s type & layout.
// If `actual_hash != 0`, verifies `actual_hash == layout->layout_hash`.
std::optional<Value> unpack_c_struct_bytes(const Value& proto,
                                           std::uint64_t actual_hash,
                                           const void* src,
                                           std::size_t src_size,
                                           std::string& err_code,
                                           std::string& err_msg);

// `CStruct` carrier value helpers (`value_type(v) == "CStruct"`).
Value make_cstruct_value(std::uint64_t layout_hash, std::shared_ptr<const std::string> bytes);
bool extract_cstruct_value(const Value& v, std::uint64_t& out_hash, std::shared_ptr<const std::string>& out_bytes);

// Core builtin implementations:
// - `cstruct_pack(val)` -> `CStruct`
// - `cstruct_bytes(val_or_cstruct)` -> `Bytes`
// - `cstruct_unpack(proto, cstruct_or_bytes)` -> `Result<T, std.error.Value>`
Value builtin_cstruct_pack(const Value& val, const SourceSpan& span);
Value builtin_cstruct_bytes(const Value& val, const SourceSpan& span);
Value builtin_cstruct_unpack(const Value& proto, const Value& raw, const SourceSpan& span);

} // namespace hua
