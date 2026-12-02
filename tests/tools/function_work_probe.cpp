#include "hua/archive.hpp"
#include "hua/vm.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
class FunctionWork final : public hua::VMCallObserver {
    struct Row {
        std::uint64_t calls{};
        std::uint64_t exclusive{};
    };

    const hua::ExecutionMetrics& metrics_;
    std::uint64_t previous_{};
    std::unordered_map<const hua::Node*, Row> rows_;
    std::vector<std::pair<const hua::Node*, Row*>> stack_;

    void account() {
        const auto now = metrics_.steps.load(std::memory_order_relaxed);
        if (!stack_.empty()) stack_.back().second->exclusive += now - previous_;
        previous_ = now;
    }

public:
    explicit FunctionWork(const hua::ExecutionMetrics& metrics) : metrics_(metrics) {}

    void enter(const hua::Node* fn, const hua::Node*, const std::vector<hua::Value>&) override {
        account();
        auto& row = rows_[fn];
        ++row.calls;
        stack_.emplace_back(fn, &row);
    }

    void leave(const hua::Node* fn, const hua::Value*) override {
        if (!fn) return;
        if (stack_.empty() || stack_.back().first != fn) {
            throw std::runtime_error("function observer stack mismatch");
        }
        account();
        stack_.pop_back();
    }

    void report(std::ostream& out) const {
        if (!stack_.empty()) throw std::runtime_error("function observer did not finish");
        std::vector<std::pair<const hua::Node*, Row>> sorted(rows_.begin(), rows_.end());
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
            return a.second.exclusive > b.second.exclusive;
        });
        out << "calls\texclusive_steps\tfunction\tfile\tline\n";
        for (const auto& [node, row] : sorted) {
            out << row.calls << '\t' << row.exclusive << '\t' << hua::declared_name(*node)
                << '\t' << node->span.file_id << '\t' << node->span.line << '\n';
        }
        std::cerr << "Observed execution steps: " << metrics_.steps.load() << '\n';
    }
};

int run(const std::filesystem::path& seed, const std::filesystem::path& input,
        const std::filesystem::path& artifact, const std::filesystem::path& profile) {
    auto image = hua::read_huab(seed);
    hua::RuntimeContext context;
    context.working_directory = std::filesystem::current_path();
    context.input = &std::cin;
    const auto input_utf8 = input.u8string(), output_utf8 = artifact.u8string();
    context.arguments = {std::string(input_utf8.begin(), input_utf8.end()),
                         std::string(output_utf8.begin(), output_utf8.end())};
    context.execution_limits = {hua::compiler_step_limit, 128, 65536};
    context.execution_metrics = std::make_shared<hua::ExecutionMetrics>();
    FunctionWork work(*context.execution_metrics);
    const auto result = hua::VirtualMachine(image.model, std::cout, &context, &work).run(image.bytecode);
    if (const int status = hua::report_entry(result, std::cerr); status != 0) return status;
    std::ofstream out(profile);
    if (!out) throw std::runtime_error("cannot open function work report");
    work.report(out);
    return out ? 0 : 1;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (argc != 5) {
        std::cerr << "usage: hua_function_work_probe SEED INPUT ARTIFACT PROFILE\n";
        return 2;
    }
    try {
        return run(argv[1], argv[2], argv[3], argv[4]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
