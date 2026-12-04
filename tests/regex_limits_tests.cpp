#include "hua/runtime.hpp"
#include "hua/tasks.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace hua;

Value call(const char* name, std::vector<Value> arguments, RuntimeContext* context = nullptr) {
    return invoke_builtin(name, arguments, {}, std::cout, {}, {}, context);
}

template<class F>
void diagnostic(const char* expected, const char* message, F operation) {
    try {
        operation();
    } catch (const Diagnostic& error) {
        if (error.code() == expected && std::string_view(error.what()).find(message) != std::string_view::npos)
            return;
        throw;
    }
    throw std::runtime_error("missing regex diagnostic");
}
}

int main() {
    std::string source;
    for (int i = 0; i < 16; ++i) source += "(.)";
    const auto expression = result_payload(call("$std$regex$compile", {Value(source)}), true, {});
    const Value input{std::string(2 * 1024 * 1024, 'a')};
    if (!cget<bool>(call("$std$regex$is_match", {expression, input}).data))
        throw std::runtime_error("ordinary first match should succeed");
    const std::vector<Value> arguments{expression, input, Value(std::int64_t{-1})};
    diagnostic("E4099", "regex work limit exceeded", [&] { call("$std$regex$find_all", arguments); });

    RuntimeContext context;
    context.cancellation = std::make_shared<Cancellation>();
    std::jthread cancel([token = context.cancellation] {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        token->requested = true;
    });
    diagnostic("E4101", "task canceled", [&] { call("$std$regex$find_all", arguments, &context); });

    const auto dot = result_payload(call("$std$regex$compile", {Value(std::string("."))}), true, {});
    const auto max = std::size_t{16} * 1024 * 1024;
    // Reject before appending a replacement plus its retained suffix.
    diagnostic("E4099", "regex replacement output exceeds", [&] {
        call("$std$regex$replace", {dot, Value(std::string("ab")), Value(std::string(max, 'x'))});
    });
}
