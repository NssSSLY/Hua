#pragma once
#include <filesystem>
#include <ostream>
#include <string>

namespace hua {

// Generate deterministic Hua JSON codec module (Type_to_json, Type_write_json, Type_from_json)
// from the fully type-checked SemanticModel of `input_file`.
int run_gen_json(const std::filesystem::path& input_file,
                 const std::filesystem::path& output_file,
                 std::ostream& out,
                 std::ostream& err);

} // namespace hua
