#pragma once

// The generated scalar entry uses the same source locations and checked
// integer operations as the full native runtime, without boxed containers.
#include "hua/source.hpp"
#include "hua/execution.hpp"
#include <array>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <variant>

namespace hn {
using I = std::int64_t;
using Str = std::string;
using hua::SourceSpan;
using Value = std::variant<I, bool, std::string_view>;

template<class T> T capture_value(T value) { return value; }
template<class T> T clone(const T& value) { return value; }
inline Value to_value(I value) { return value; }
inline Value to_value(bool value) { return value; }
inline Value to_value(const Str& value) { return std::string_view(value); }

[[noreturn]] void fail(const SourceSpan& site, const char* message, const char* code);

struct ScalarState {
    static constexpr unsigned call_limit = hua::default_call_limit;
    std::array<const SourceSpan*, call_limit> sites{};
    unsigned depth = 0;
};
inline ScalarState scalar_state;

inline unsigned enter_scalar(const SourceSpan& site) {
    const unsigned d = scalar_state.depth;
    if (d >= ScalarState::call_limit) [[unlikely]] {
        const auto message = "function call depth limit exceeded (" + std::to_string(ScalarState::call_limit) + ")";
        fail(site, message.c_str(), "E4099");
    }
#ifdef _WIN32
    if (d >= 128 && hua::native_stack_available() < 128 * 1024) [[unlikely]] {
        fail(site, "native stack reserve exhausted", "E4099");
    }
#endif
    scalar_state.sites[d] = &site;
    scalar_state.depth = d + 1;
    return d;
}
inline void leave_scalar(unsigned previous) { scalar_state.depth = previous; }
template<bool CountSteps, bool Tasks> inline unsigned enter(const SourceSpan& site) {
    static_assert(!CountSteps && !Tasks);
    return enter_scalar(site);
}
template<bool Tasks> inline void leave(unsigned depth) {
    static_assert(!Tasks);
    leave_scalar(depth);
}

inline I add(I a, I b, const SourceSpan& site) {
    I result;
    if (__builtin_add_overflow(a, b, &result)) [[unlikely]] fail(site, "integer overflow", "E4002");
    return result;
}
inline I sub(I a, I b, const SourceSpan& site) {
    I result;
    if (__builtin_sub_overflow(a, b, &result)) [[unlikely]] fail(site, "integer overflow", "E4002");
    return result;
}
inline I mul(I a, I b, const SourceSpan& site) {
    I result;
    if (__builtin_mul_overflow(a, b, &result)) [[unlikely]] fail(site, "integer overflow", "E4002");
    return result;
}
inline I neg(I value, const SourceSpan& site) { return sub(0, value, site); }
inline I floor_div(I a, I b, const SourceSpan& site) {
    if (!b) [[unlikely]] fail(site, "division by zero", "E4004");
    if (a >= 0 && b > 0) return a / b;
    if (a == std::numeric_limits<I>::min() && b == -1) [[unlikely]]
        fail(site, "integer division overflow", "E4002");
    const I r = a % b;
    return a / b - (r != 0 && ((r < 0) != (b < 0)));
}
inline I mod(I a, I b, const SourceSpan& site) {
    if (!b) [[unlikely]] fail(site, "division by zero", "E4004");
    if (a >= 0 && b > 0) return a % b;
    if (a == std::numeric_limits<I>::min() && b == -1) return 0;
    const I r = a % b;
    return r != 0 && ((r < 0) != (b < 0)) ? r + b : r;
}
inline I bit_and(I a, I b, const SourceSpan&) {
    return static_cast<I>(static_cast<std::uint64_t>(a) & static_cast<std::uint64_t>(b));
}
inline I bit_or(I a, I b, const SourceSpan&) {
    return static_cast<I>(static_cast<std::uint64_t>(a) | static_cast<std::uint64_t>(b));
}
inline I bit_xor(I a, I b, const SourceSpan&) {
    return static_cast<I>(static_cast<std::uint64_t>(a) ^ static_cast<std::uint64_t>(b));
}
inline I shl(I a, I b, const SourceSpan& site) {
    if (static_cast<std::uint64_t>(b) >= 64) [[unlikely]] fail(site, "shift count must be in 0..64", "E4005");
    const unsigned s = static_cast<unsigned>(b);
    const I out = static_cast<I>(static_cast<std::uint64_t>(a) << s);
    if ((out >> s) != a) [[unlikely]] fail(site, "integer overflow", "E4002");
    return out;
}
inline I shr(I a, I b, const SourceSpan& site) {
    if (static_cast<std::uint64_t>(b) >= 64) [[unlikely]] fail(site, "shift count must be in 0..64", "E4005");
    return a >> static_cast<unsigned>(b);
}
inline I ipow(I a, I b, const SourceSpan& site) {
    if (b < 0) [[unlikely]] fail(site, "negative integer exponent requires explicit float operands", "E4005");
    I result = 1;
    std::uint64_t exp = static_cast<std::uint64_t>(b);
    while (exp) {
        if (exp & 1) result = mul(result, a, site);
        exp >>= 1;
        if (exp) a = mul(a, a, site);
    }
    return result;
}
inline Str concat(const Str& a, const Str& b, const SourceSpan&) { return a + b; }
void print(const SourceSpan& site, std::initializer_list<Value> arguments);
int run_main(int argc, char** argv, const SourceSpan& main_site, Value (*body)());
inline int run_main(int argc, char** argv, const SourceSpan& main_site, Value (*body)(), bool) {
    return run_main(argc, argv, main_site, body);
}
}
