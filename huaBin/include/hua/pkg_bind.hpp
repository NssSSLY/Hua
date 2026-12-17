#pragma once
// Automatic external library binder (`hua pkg bind cpp ...` / `hua pkg bind python ...` / `hua pkg bind --refresh ...`).
#include <filesystem>
#include <iosfwd>
#include <string>
#include <vector>

namespace hua {
int pkg_bind_command(const std::vector<std::string>& args,
                     const std::filesystem::path& exe_path,
                     std::ostream& out,
                     std::ostream& err);
} // namespace hua
