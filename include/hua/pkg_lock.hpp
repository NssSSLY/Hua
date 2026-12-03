#pragma once
// Deterministic package lockfile (hua.lock) generation and integrity verification.
#include <filesystem>
#include <iosfwd>

namespace hua {
int pkg_lock_command(const std::filesystem::path& project_dir, std::ostream& out, std::ostream& err);
int pkg_check_command(const std::filesystem::path& project_dir, std::ostream& out, std::ostream& err);
} // namespace hua
