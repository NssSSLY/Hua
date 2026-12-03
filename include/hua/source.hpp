#pragma once
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace hua {
#ifdef _WIN32
std::size_t native_stack_available() noexcept;
#endif
struct SourceSpan {
    std::string file_id;
    std::size_t start_offset{}, end_offset{}, line{1}, column{1};
    bool operator==(const SourceSpan&) const=default;
};
struct SourceContext {SourceSpan span;std::string message;};
struct SourceTrace {
    std::vector<SourceContext> sites;
    bool truncated{};
    void add(const SourceSpan&,std::string message);
};
std::string render_source_trace(const SourceTrace&);
class Source {
public:
    Source(std::string filename, std::string text);
    const std::string& filename() const { return filename_; }
    const std::string& text() const { return text_; }
    SourceSpan span(std::size_t start, std::size_t end) const;
    std::string_view line_text(std::size_t number) const;
private:
    std::string filename_, text_;
    std::vector<std::size_t> line_starts_;
};
class Diagnostic final : public std::runtime_error {
public:
    Diagnostic(std::string code, SourceSpan span, std::string message, std::string help = {});
    const std::string& code() const { return code_; }
    bool is_warning() const { return code_.starts_with('W'); }
    const std::string& help() const { return help_; }
    const SourceSpan& span() const { return span_; }
    std::string render(const Source& source) const;
    Diagnostic located(const SourceSpan&) const;
    void add_context(const SourceSpan&,std::string message);
    void add_trace(const SourceTrace&);
    const SourceTrace& trace() const{return trace_;}
private:
    std::string code_, help_;
    SourceSpan span_;
    SourceTrace trace_;
};
inline constexpr std::size_t check_diagnostic_limit = 32;
void order_check_diagnostics(std::vector<Diagnostic>&);
}
