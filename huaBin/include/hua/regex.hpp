#pragma once
#include "hua/stdlib.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace hua {
struct RegexData;
struct RegexMatchData;
struct ProcessChildData;
Value invoke_regex_standard(const StandardFunction& function, const std::vector<Value>& arguments,
                            const SourceSpan& span, RuntimeContext* context);
} // namespace hua
