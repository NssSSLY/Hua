#pragma once
#include <iosfwd>
#include <string>
#include <vector>

namespace hua::native_linux {
int build(const std::vector<std::string>& args, std::ostream& output);
int run(const std::vector<std::string>& args);
}
