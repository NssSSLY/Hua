#pragma once
#include <iosfwd>
#include <string>
#include <vector>

namespace hua::native_linux {
int build(const std::string& file, const std::string* destination, std::ostream& output);
int run(const std::vector<std::string>& args);
}
