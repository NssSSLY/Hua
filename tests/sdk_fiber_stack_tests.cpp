// Windows: an SDK compiler root inherits its PE reserve, children stay small.
#include "hua/native_rt.hpp"
#include <atomic>
#include <iostream>

namespace {
constexpr std::size_t MiB = 1024 * 1024;
std::size_t root_available{};
std::atomic<std::size_t> child_available{};
const hua::SourceSpan site{};

hn::Value body() {
    root_available = hua::native_stack_available();
    auto child = hn::start_task([] {
        child_available = hua::native_stack_available();
        return hn::Value{};
    }, "void", site);
    hn::await_task(child, site);
    return {};
}
}

int main(int argc, char** argv) {
    int rc = hn::run_main(argc, argv, site, body, true);
    if (rc) return rc;
    std::cout << "root=" << root_available << " child=" << child_available.load() << '\n';
    return root_available > 63 * MiB && root_available <= 64 * MiB &&
           child_available > 7 * MiB && child_available <= 8 * MiB ? 0 : 1;
}
