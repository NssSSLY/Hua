#pragma once
// User-facing per-function CPU profiler built on VMCallObserver.
// Zero overhead when --profile-cpu is not enabled.
#include "hua/vm.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <ostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace hua {

class CpuProfiler final : public VMCallObserver {
public:
    struct Stats {
        std::string name;
        std::string file;
        std::size_t line{};
        std::uint64_t calls{};
        std::uint64_t inclusive_ns{};
        std::uint64_t exclusive_ns{};
    };

    void enter(const Node* callee, const Node*, const std::vector<Value>&) override {
        const auto now = Clock::now();
        stack_.push_back({callee, now, 0});
    }

    void leave(const Node* callee, const Value*) override {
        if (stack_.empty()) return;
        const auto now = Clock::now();
        const auto frame = stack_.back();
        stack_.pop_back();
        const auto elapsed = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(now - frame.start).count());
        const std::uint64_t self_ns = elapsed > frame.child_ns ? (elapsed - frame.child_ns) : 0;
        if (!stack_.empty()) stack_.back().child_ns += elapsed;

        auto& st = stats_[callee];
        if (st.calls == 0 && callee) {
            st.name = declared_name(*callee);
            st.file = callee->span.file_id;
            st.line = callee->span.line;
        }
        ++st.calls;
        st.inclusive_ns += elapsed;
        st.exclusive_ns += self_ns;
    }

    void render_json(std::ostream& out) const {
        std::vector<const Stats*> rows;
        rows.reserve(stats_.size());
        for (const auto& [_, st] : stats_) rows.push_back(&st);
        std::sort(rows.begin(), rows.end(), [](const Stats* a, const Stats* b) {
            if (a->exclusive_ns != b->exclusive_ns) return a->exclusive_ns > b->exclusive_ns;
            if (a->inclusive_ns != b->inclusive_ns) return a->inclusive_ns > b->inclusive_ns;
            return a->name < b->name;
        });

        auto escape = [](const std::string& s) {
            std::string r;
            r.reserve(s.size() + 4);
            for (unsigned char c : s) {
                if (c == '\\') r += "\\\\";
                else if (c == '"') r += "\\\"";
                else if (c == '\n') r += "\\n";
                else if (c == '\r') r += "\\r";
                else if (c == '\t') r += "\\t";
                else if (c >= 0x20) r.push_back(static_cast<char>(c));
            }
            return r;
        };

        out << "{\"schema\":\"hua.profile.cpu.v1\",\"functions\":[";
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (i) out << ',';
            const auto& r = *rows[i];
            out << "{\"name\":\"" << escape(r.name)
                << "\",\"file\":\"" << escape(r.file)
                << "\",\"line\":" << r.line
                << ",\"calls\":" << r.calls
                << ",\"inclusive_ns\":" << r.inclusive_ns
                << ",\"exclusive_ns\":" << r.exclusive_ns << '}';
        }
        out << "]}\n";
    }

private:
    using Clock = std::chrono::steady_clock;
    struct ActiveFrame {
        const Node* fn{};
        Clock::time_point start{};
        std::uint64_t child_ns{};
    };
    std::vector<ActiveFrame> stack_;
    std::unordered_map<const Node*, Stats> stats_;
};

} // namespace hua
