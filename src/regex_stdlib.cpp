#include "hua/regex.hpp"
#include "hua/stream.hpp"
#include "hua/tasks.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hua {
namespace {
constexpr std::size_t kMaxPatternBytes = 4096;
constexpr std::size_t kMaxNfaStates = 4096;
constexpr std::size_t kMaxTextBytes = 16 * 1024 * 1024;
constexpr std::size_t kMaxMatches = 1000000;
constexpr int kMaxGroups = 64;
constexpr std::size_t kMaxWork = 64 * 1024 * 1024;

struct MatchWork {
    RuntimeContext* context;
    const SourceSpan& span;
    std::size_t used{};

    void charge(std::size_t units = 1) {
        if (units > kMaxWork - used)
            runtime_error(span, "regex work limit exceeded (67108864)", "E4099");
        const auto previous = used;
        used += units;
        if ((previous >> 10) != (used >> 10)) task_checkpoint(context, span);
    }
};

// Callers validate UTF-8 once before decoding. Positions remain byte offsets.
std::uint32_t read_scalar(std::string_view text, std::size_t& pos) {
    const auto lead = static_cast<unsigned char>(text[pos++]);
    if (lead < 0x80) return lead;
    const unsigned extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
    std::uint32_t scalar = lead & (0x7fu >> (extra + 1));
    for (unsigned i = 0; i < extra; ++i)
        scalar = (scalar << 6) | (static_cast<unsigned char>(text[pos++]) & 0x3fu);
    return scalar;
}

std::size_t next_match_start(std::string_view text, std::size_t start, std::size_t end) {
    if (end > start) return end;
    if (end == text.size()) return end + 1;
    read_scalar(text, end);
    return end;
}

enum class NfaOp : std::uint8_t {
    Match,
    Scalar,
    Any,          // any Unicode scalar except '\n'
    AnyAll,       // any Unicode scalar including '\n' (?s)
    Class,        // character class
    Bol,          // ^ (start of text)
    Eol,          // $ (end of text)
    LineBol,      // ^ in (?m) mode
    LineEol,      // $ in (?m) mode
    WordBound,    // \b
    NotWordBound, // \B
    Save,         // save current byte offset to capture slot (class_idx = slot)
    Jmp,
    Split,        // prefers out1 over out2
};

struct NfaInst {
    NfaOp op{NfaOp::Match};
    std::uint32_t scalar{};
    int out1{-1};
    int out2{-1};
    int class_idx{-1}; // CharClass index for Class, or slot index for Save
};

struct CharClass {
    std::array<std::uint64_t, 4> bits{};
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
    bool all_wide{};
    bool negated{};

    void add_range(std::uint32_t first, std::uint32_t last) {
        const auto low_last = std::min(last, 255u);
        for (auto c = first; c <= low_last; ++c)
            bits[c >> 6] |= std::uint64_t{1} << (c & 63);
        if (last > 255) ranges.emplace_back(std::max(first, 256u), last);
    }
    void set(std::uint32_t c) { add_range(c, c); }

    void finish(bool negate) {
        negated = negate;
        std::sort(ranges.begin(), ranges.end());
        std::size_t size = 0;
        for (auto [first, last] : ranges) {
            if (size && first <= ranges[size - 1].second + 1)
                ranges[size - 1].second = std::max(ranges[size - 1].second, last);
            else
                ranges[size++] = {first, last};
        }
        ranges.resize(size);
    }
    bool test(std::uint32_t c) const {
        if (c <= 255) return (((bits[c >> 6] >> (c & 63)) & 1) != 0) != negated;
        if (all_wide) return !negated;
        const auto next = std::upper_bound(ranges.begin(), ranges.end(), c,
            [](std::uint32_t scalar, const auto& range) { return scalar < range.first; });
        const bool inside = next != ranges.begin() && c <= (next - 1)->second;
        return inside != negated;
    }
    void add_icase_ascii() {
        for (int c = 'A'; c <= 'Z'; ++c) {
            bool up = test(static_cast<unsigned char>(c));
            bool lo = test(static_cast<unsigned char>(c + 32));
            if (up || lo) {
                set(static_cast<unsigned char>(c));
                set(static_cast<unsigned char>(c + 32));
            }
        }
    }
};

struct RegexFlags {
    bool icase{false};
    bool multiline{false};
    bool dotall{false};
};

bool is_word_byte(unsigned char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool is_ident_start(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool is_ident_cont(char c) noexcept {
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

void add_shorthand(CharClass& cc, char code) {
    bool neg = (code == 'D' || code == 'W' || code == 'S');
    char base = static_cast<char>(std::tolower(static_cast<unsigned char>(code)));
    CharClass tmp;
    auto add_range = [&](int lo, int hi) {
        for (int c = lo; c <= hi; ++c) tmp.set(static_cast<unsigned char>(c));
    };
    if (base == 'd') {
        add_range('0', '9');
    } else if (base == 'w') {
        add_range('0', '9');
        add_range('A', 'Z');
        add_range('a', 'z');
        tmp.set('_');
    } else if (base == 's') {
        tmp.set(' '); tmp.set('\t'); tmp.set('\n'); tmp.set('\r'); tmp.set('\f'); tmp.set('\v');
    }
    if (neg) cc.all_wide = true;
    for (std::size_t i = 0; i < cc.bits.size(); ++i) cc.bits[i] |= neg ? ~tmp.bits[i] : tmp.bits[i];
}
} // namespace

struct RegexData {
    std::string source;
    std::vector<NfaInst> code;
    std::vector<CharClass> classes;
    std::vector<std::string> group_names; // index 0 is "", 1..N are group names or ""
    std::unordered_map<std::string, int> named_groups;
    int num_groups{1}; // includes group 0
    int start{0};
};

struct RegexMatchData {
    std::shared_ptr<const RegexData> pattern;
    std::shared_ptr<const std::string> text;
    std::vector<std::int64_t> slots; // size = 2 * pattern->num_groups
};

namespace {
struct PatchTarget {
    int inst{};
    bool second{};
};

struct NfaFrag {
    int start{-1};
    int code_begin{0};
    int code_end{0};
    std::vector<PatchTarget> outs;
};

class Compiler {
    std::string_view pat_;
    std::size_t pos_{0};
    int depth_{0};
    RegexFlags flags_{};
    std::vector<NfaInst> code_;
    std::vector<CharClass> classes_;
    std::vector<std::string> group_names_{""}; // group 0
    std::unordered_map<std::string, int> named_groups_;
    std::string err_;

    bool fail(std::string msg) {
        if (err_.empty()) err_ = std::move(msg);
        return false;
    }
    int emit(NfaInst inst) {
        if (code_.size() >= kMaxNfaStates) {
            fail("regex exceeds maximum NFA state limit");
            return -1;
        }
        int id = static_cast<int>(code_.size());
        code_.push_back(inst);
        return id;
    }
    void patch(const std::vector<PatchTarget>& outs, int target) {
        for (const auto& p : outs) {
            if (p.inst < 0 || p.inst >= static_cast<int>(code_.size())) continue;
            if (p.second) code_[p.inst].out2 = target;
            else code_[p.inst].out1 = target;
        }
    }
    NfaFrag concat(NfaFrag a, NfaFrag b) {
        if (a.start < 0) return b;
        if (b.start < 0) return a;
        patch(a.outs, b.start);
        return {a.start, std::min(a.code_begin, b.code_begin), std::max(a.code_end, b.code_end), std::move(b.outs)};
    }
    NfaFrag make_empty() {
        int id = emit({NfaOp::Jmp, 0, -1, -1, -1});
        if (id < 0) return {};
        return {id, id, id + 1, {{id, false}}};
    }

    // Clone a contiguous slice of NFA instructions [f.code_begin, f.code_end) for {m,n}.
    std::optional<NfaFrag> clone_frag(const NfaFrag& f) {
        const int count = f.code_end - f.code_begin;
        if (count <= 0) return make_empty();
        if (code_.size() + static_cast<std::size_t>(count) > kMaxNfaStates) {
            fail("regex exceeds maximum NFA state limit");
            return std::nullopt;
        }
        const int base = static_cast<int>(code_.size());
        const int delta = base - f.code_begin;
        code_.reserve(code_.size() + static_cast<std::size_t>(count));
        for (int i = f.code_begin; i < f.code_end; ++i) {
            NfaInst copy = code_[i];
            if (copy.out1 >= f.code_begin && copy.out1 < f.code_end) copy.out1 += delta;
            if (copy.out2 >= f.code_begin && copy.out2 < f.code_end) copy.out2 += delta;
            code_.push_back(copy);
        }
        std::vector<PatchTarget> outs;
        outs.reserve(f.outs.size());
        for (const auto& p : f.outs) outs.push_back({p.inst + delta, p.second});
        return NfaFrag{f.start + delta, base, base + count, std::move(outs)};
    }

    std::optional<NfaFrag> emit_scalar(std::uint32_t b) {
        if (flags_.icase && ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z'))) {
            CharClass cc;
            cc.set(b);
            cc.add_icase_ascii();
            int cidx = static_cast<int>(classes_.size());
            classes_.push_back(std::move(cc));
            int id = emit({NfaOp::Class, 0, -1, -1, cidx});
            if (id < 0) return std::nullopt;
            return NfaFrag{id, id, id + 1, {{id, false}}};
        }
        int id = emit({NfaOp::Scalar, b, -1, -1, -1});
        if (id < 0) return std::nullopt;
        return NfaFrag{id, id, id + 1, {{id, false}}};
    }

    bool parse_escape_scalar(std::uint32_t& out, bool& is_class, char& class_code, bool allow_boundary, int& boundary) {
        is_class = false;
        boundary = 0;
        if (pos_ >= pat_.size()) return fail("trailing backslash in regex");
        const char c = pat_[pos_];
        if (static_cast<unsigned char>(c) >= 0x80) {
            out = read_scalar(pat_, pos_);
            return true;
        }
        ++pos_;
        switch (c) {
            case 'n': out = '\n'; return true;
            case 'r': out = '\r'; return true;
            case 't': out = '\t'; return true;
            case 'f': out = '\f'; return true;
            case 'v': out = '\v'; return true;
            case 'd': case 'D': case 'w': case 'W': case 's': case 'S':
                is_class = true; class_code = c; return true;
            case 'b':
                if (allow_boundary) { boundary = 1; return true; }
                out = '\b'; return true;
            case 'B':
                if (allow_boundary) { boundary = -1; return true; }
                out = static_cast<unsigned char>(c); return true;
            default:
                out = static_cast<unsigned char>(c);
                return true;
        }
    }

    std::optional<NfaFrag> parse_class() {
        CharClass cc;
        bool negate = false;
        if (pos_ < pat_.size() && pat_[pos_] == '^') {
            negate = true;
            ++pos_;
        }
        bool first = true;
        while (pos_ < pat_.size()) {
            if (!first && pat_[pos_] == ']') {
                ++pos_;
                if (flags_.icase) cc.add_icase_ascii();
                cc.finish(negate);
                int cidx = static_cast<int>(classes_.size());
                classes_.push_back(std::move(cc));
                int id = emit({NfaOp::Class, 0, -1, -1, cidx});
                if (id < 0) return std::nullopt;
                return NfaFrag{id, id, id + 1, {{id, false}}};
            }
            first = false;
            std::uint32_t ch = 0;
            bool is_sh = false;
            char sh_code = 0;
            int unused_b = 0;
            if (pat_[pos_] == '\\') {
                ++pos_;
                if (!parse_escape_scalar(ch, is_sh, sh_code, false, unused_b)) return std::nullopt;
                if (is_sh) {
                    add_shorthand(cc, sh_code);
                    continue;
                }
            } else {
                ch = read_scalar(pat_, pos_);
            }
            if (pos_ + 1 < pat_.size() && pat_[pos_] == '-' && pat_[pos_ + 1] != ']') {
                ++pos_; // skip '-'
                std::uint32_t hi = 0;
                bool hi_sh = false;
                char hi_code = 0;
                if (pat_[pos_] == '\\') {
                    ++pos_;
                    if (!parse_escape_scalar(hi, hi_sh, hi_code, false, unused_b)) return std::nullopt;
                    if (hi_sh) { fail("shorthand class cannot be range endpoint"); return std::nullopt; }
                } else {
                    hi = read_scalar(pat_, pos_);
                }
                if (hi < ch) { fail("invalid character range in regex class"); return std::nullopt; }
                cc.add_range(ch, hi);
            } else {
                cc.set(ch);
            }
        }
        fail("unterminated character class '[' in regex");
        return std::nullopt;
    }

    std::optional<NfaFrag> wrap_group(int gid, NfaFrag inner) {
        const int open_id = emit({NfaOp::Save, 0, inner.start, -1, 2 * gid});
        if (open_id < 0) return std::nullopt;
        const int close_id = emit({NfaOp::Save, 0, -1, -1, 2 * gid + 1});
        if (close_id < 0) return std::nullopt;
        patch(inner.outs, close_id);
        int begin = std::min(open_id, inner.code_begin);
        int end = std::max(close_id + 1, inner.code_end);
        return NfaFrag{open_id, begin, end, {{close_id, false}}};
    }

    bool parse_group_name(std::string& name_out) {
        if (pos_ >= pat_.size() || !is_ident_start(pat_[pos_])) {
            return fail("invalid capture group name in regex");
        }
        std::size_t start = pos_++;
        while (pos_ < pat_.size() && is_ident_cont(pat_[pos_])) ++pos_;
        if (pos_ >= pat_.size() || pat_[pos_] != '>') {
            return fail("unterminated capture group name in regex");
        }
        name_out = std::string(pat_.substr(start, pos_ - start));
        ++pos_; // consume '>'
        if (named_groups_.count(name_out)) {
            return fail("duplicate capture group name '" + name_out + "'");
        }
        return true;
    }

    std::optional<NfaFrag> parse_group() {
        if (++depth_ > 64) { fail("regex group nesting limit exceeded"); return std::nullopt; }
        const RegexFlags saved_flags = flags_;
        bool capturing = true;
        std::string group_name;

        if (pos_ < pat_.size() && pat_[pos_] == '?') {
            ++pos_;
            if (pos_ >= pat_.size()) { fail("unterminated group '(?' in regex"); return std::nullopt; }
            if (pat_[pos_] == ':') {
                ++pos_;
                capturing = false;
            } else if (pat_[pos_] == '<' || (pat_[pos_] == 'P' && pos_ + 1 < pat_.size() && pat_[pos_ + 1] == '<')) {
                if (pat_[pos_] == 'P') ++pos_;
                ++pos_; // consume '<'
                if (!parse_group_name(group_name)) { --depth_; return std::nullopt; }
                capturing = true;
            } else if (pat_[pos_] == 'i' || pat_[pos_] == 'm' || pat_[pos_] == 's' || pat_[pos_] == '-') {
                RegexFlags next_flags = flags_;
                bool enable = true;
                bool saw_flag = false;
                while (pos_ < pat_.size() && pat_[pos_] != ')' && pat_[pos_] != ':') {
                    char fc = pat_[pos_++];
                    if (fc == '-') { enable = false; continue; }
                    if (fc == 'i') { next_flags.icase = enable; saw_flag = true; }
                    else if (fc == 'm') { next_flags.multiline = enable; saw_flag = true; }
                    else if (fc == 's') { next_flags.dotall = enable; saw_flag = true; }
                    else { fail("unsupported inline regex flag"); --depth_; return std::nullopt; }
                }
                if (!saw_flag || pos_ >= pat_.size()) {
                    fail("invalid inline regex flag group");
                    --depth_;
                    return std::nullopt;
                }
                if (pat_[pos_] == ')') {
                    // Bare inline flag directive (?i) applies to the remainder of the enclosing group.
                    ++pos_;
                    flags_ = next_flags;
                    --depth_;
                    return make_empty();
                }
                // Scoped flag group (?i:...)
                ++pos_; // consume ':'
                flags_ = next_flags;
                capturing = false;
            } else {
                fail("unsupported group extension '(?' in regex");
                --depth_;
                return std::nullopt;
            }
        }

        int gid = -1;
        if (capturing) {
            if (static_cast<int>(group_names_.size()) >= kMaxGroups) {
                fail("regex capture group limit (64) exceeded");
                --depth_;
                return std::nullopt;
            }
            gid = static_cast<int>(group_names_.size());
            group_names_.push_back(group_name);
            if (!group_name.empty()) named_groups_.emplace(group_name, gid);
        }

        auto inner = parse_alt();
        flags_ = saved_flags;
        --depth_;
        if (!inner) return std::nullopt;
        if (pos_ >= pat_.size() || pat_[pos_] != ')') { fail("unclosed '(' in regex"); return std::nullopt; }
        ++pos_;
        if (capturing) return wrap_group(gid, std::move(*inner));
        return inner;
    }

    std::optional<NfaFrag> parse_atom() {
        if (pos_ >= pat_.size()) return std::nullopt;
        char c = pat_[pos_];
        if (c == '(') {
            ++pos_;
            return parse_group();
        }
        if (c == '[') {
            ++pos_;
            return parse_class();
        }
        if (c == '.') {
            ++pos_;
            int id = emit({flags_.dotall ? NfaOp::AnyAll : NfaOp::Any, 0, -1, -1, -1});
            if (id < 0) return std::nullopt;
            return NfaFrag{id, id, id + 1, {{id, false}}};
        }
        if (c == '^') {
            ++pos_;
            int id = emit({flags_.multiline ? NfaOp::LineBol : NfaOp::Bol, 0, -1, -1, -1});
            if (id < 0) return std::nullopt;
            return NfaFrag{id, id, id + 1, {{id, false}}};
        }
        if (c == '$') {
            ++pos_;
            int id = emit({flags_.multiline ? NfaOp::LineEol : NfaOp::Eol, 0, -1, -1, -1});
            if (id < 0) return std::nullopt;
            return NfaFrag{id, id, id + 1, {{id, false}}};
        }
        if (c == '\\') {
            ++pos_;
            std::uint32_t b = 0;
            bool is_sh = false;
            char sh_code = 0;
            int boundary = 0;
            if (!parse_escape_scalar(b, is_sh, sh_code, true, boundary)) return std::nullopt;
            if (boundary != 0) {
                int id = emit({boundary > 0 ? NfaOp::WordBound : NfaOp::NotWordBound, 0, -1, -1, -1});
                if (id < 0) return std::nullopt;
                return NfaFrag{id, id, id + 1, {{id, false}}};
            }
            if (is_sh) {
                CharClass cc;
                add_shorthand(cc, sh_code);
                int cidx = static_cast<int>(classes_.size());
                classes_.push_back(std::move(cc));
                int id = emit({NfaOp::Class, 0, -1, -1, cidx});
                if (id < 0) return std::nullopt;
                return NfaFrag{id, id, id + 1, {{id, false}}};
            }
            return emit_scalar(b);
        }
        if (c == '*' || c == '+' || c == '?') {
            fail("quantifier without preceding atom");
            return std::nullopt;
        }
        return emit_scalar(read_scalar(pat_, pos_));
    }

    bool consume_lazy() {
        if (pos_ < pat_.size() && pat_[pos_] == '?') {
            ++pos_;
            return true;
        }
        return false;
    }

    std::optional<NfaFrag> parse_quantified() {
        auto atom = parse_atom();
        if (!atom) return std::nullopt;

        while (pos_ < pat_.size()) {
            char q = pat_[pos_];
            if (q == '*') {
                ++pos_;
                const bool lazy = consume_lazy();
                int sp = lazy ? emit({NfaOp::Split, 0, -1, atom->start, -1})
                              : emit({NfaOp::Split, 0, atom->start, -1, -1});
                if (sp < 0) return std::nullopt;
                patch(atom->outs, sp);
                atom = NfaFrag{sp, std::min(atom->code_begin, sp), std::max(atom->code_end, sp + 1), {{sp, !lazy}}};
            } else if (q == '+') {
                ++pos_;
                const bool lazy = consume_lazy();
                int sp = lazy ? emit({NfaOp::Split, 0, -1, atom->start, -1})
                              : emit({NfaOp::Split, 0, atom->start, -1, -1});
                if (sp < 0) return std::nullopt;
                patch(atom->outs, sp);
                atom = NfaFrag{atom->start, std::min(atom->code_begin, sp), std::max(atom->code_end, sp + 1), {{sp, !lazy}}};
            } else if (q == '?') {
                ++pos_;
                const bool lazy = consume_lazy();
                int sp = lazy ? emit({NfaOp::Split, 0, -1, atom->start, -1})
                              : emit({NfaOp::Split, 0, atom->start, -1, -1});
                if (sp < 0) return std::nullopt;
                auto outs = std::move(atom->outs);
                outs.push_back({sp, !lazy});
                atom = NfaFrag{sp, std::min(atom->code_begin, sp), std::max(atom->code_end, sp + 1), std::move(outs)};
            } else if (q == '{') {
                std::size_t save = pos_++;
                int lo = 0, hi = -1;
                bool has_lo = false, has_comma = false, has_hi = false;
                while (pos_ < pat_.size() && std::isdigit(static_cast<unsigned char>(pat_[pos_]))) {
                    has_lo = true;
                    lo = lo * 10 + (pat_[pos_++] - '0');
                    if (lo > 100) { fail("regex repetition bound exceeds 100"); return std::nullopt; }
                }
                if (pos_ < pat_.size() && pat_[pos_] == ',') {
                    has_comma = true;
                    ++pos_;
                    hi = 0;
                    while (pos_ < pat_.size() && std::isdigit(static_cast<unsigned char>(pat_[pos_]))) {
                        has_hi = true;
                        hi = hi * 10 + (pat_[pos_++] - '0');
                        if (hi > 100) { fail("regex repetition bound exceeds 100"); return std::nullopt; }
                    }
                }
                if (!has_lo || pos_ >= pat_.size() || pat_[pos_] != '}') {
                    pos_ = save;
                    break;
                }
                ++pos_; // consume '}'
                if (!has_comma) hi = lo;
                else if (!has_hi) hi = -1; // unbounded {lo,}
                else if (hi < lo) { fail("regex repetition {m,n} has n < m"); return std::nullopt; }
                const bool lazy = consume_lazy();

                const NfaFrag proto = *atom;
                NfaFrag res = make_empty();
                if (!err_.empty()) return std::nullopt;
                bool used_proto = false;
                auto take_copy = [&]() -> std::optional<NfaFrag> {
                    if (!used_proto) { used_proto = true; return proto; }
                    return clone_frag(proto);
                };
                for (int i = 0; i < lo; ++i) {
                    auto f = take_copy();
                    if (!f) return std::nullopt;
                    res = concat(std::move(res), std::move(*f));
                }
                if (hi < 0) {
                    auto f = take_copy();
                    if (!f) return std::nullopt;
                    int sp = lazy ? emit({NfaOp::Split, 0, -1, f->start, -1})
                                  : emit({NfaOp::Split, 0, f->start, -1, -1});
                    if (sp < 0) return std::nullopt;
                    patch(f->outs, sp);
                    res = concat(std::move(res), NfaFrag{sp, std::min(f->code_begin, sp), std::max(f->code_end, sp + 1), {{sp, !lazy}}});
                } else {
                    for (int i = lo; i < hi; ++i) {
                        auto f = take_copy();
                        if (!f) return std::nullopt;
                        int sp = lazy ? emit({NfaOp::Split, 0, -1, f->start, -1})
                                      : emit({NfaOp::Split, 0, f->start, -1, -1});
                        if (sp < 0) return std::nullopt;
                        auto outs = std::move(f->outs);
                        outs.push_back({sp, !lazy});
                        res = concat(std::move(res), NfaFrag{sp, std::min(f->code_begin, sp), std::max(f->code_end, sp + 1), std::move(outs)});
                    }
                }
                atom = std::move(res);
            } else {
                break;
            }
        }
        return atom;
    }

    std::optional<NfaFrag> parse_seq() {
        NfaFrag res;
        bool any = false;
        while (pos_ < pat_.size() && pat_[pos_] != '|' && pat_[pos_] != ')') {
            auto f = parse_quantified();
            if (!f) return std::nullopt;
            res = any ? concat(std::move(res), std::move(*f)) : std::move(*f);
            any = true;
        }
        if (!any) return make_empty();
        return res;
    }

    std::optional<NfaFrag> parse_alt() {
        const RegexFlags saved = flags_;
        auto left = parse_seq();
        if (!left) { flags_ = saved; return std::nullopt; }
        while (pos_ < pat_.size() && pat_[pos_] == '|') {
            ++pos_;
            flags_ = saved;
            auto right = parse_seq();
            if (!right) { flags_ = saved; return std::nullopt; }
            int sp = emit({NfaOp::Split, 0, left->start, right->start, -1});
            if (sp < 0) { flags_ = saved; return std::nullopt; }
            auto outs = std::move(left->outs);
            outs.insert(outs.end(), right->outs.begin(), right->outs.end());
            int begin = std::min({left->code_begin, right->code_begin, sp});
            int end = std::max({left->code_end, right->code_end, sp + 1});
            left = NfaFrag{sp, begin, end, std::move(outs)};
        }
        return left;
    }

public:
    Compiler(std::string_view p, RegexFlags f) : pat_(p), flags_(f) {}
    std::shared_ptr<RegexData> compile(std::string& err_out) {
        if (pat_.size() > kMaxPatternBytes) {
            err_out = "regex pattern exceeds 4096 bytes";
            return nullptr;
        }
        auto frag = parse_alt();
        if (!frag || !err_.empty()) {
            err_out = err_.empty() ? "invalid regex pattern" : err_;
            return nullptr;
        }
        if (pos_ != pat_.size()) {
            err_out = "unexpected ')' in regex pattern";
            return nullptr;
        }
        int match_id = emit({NfaOp::Match, 0, -1, -1, -1});
        if (match_id < 0) {
            err_out = err_;
            return nullptr;
        }
        patch(frag->outs, match_id);
        auto data = std::make_shared<RegexData>();
        data->source = std::string(pat_);
        data->code = std::move(code_);
        data->classes = std::move(classes_);
        data->group_names = std::move(group_names_);
        data->named_groups = std::move(named_groups_);
        data->num_groups = static_cast<int>(data->group_names.size());
        data->start = frag->start;
        return data;
    }
};

struct PikeThread {
    int pc{};
    std::vector<std::int64_t> slots;
};

// Strict linear-time PikeVM leftmost-first search starting at or after `from`.
std::optional<std::vector<std::int64_t>> pike_find_from(const RegexData& re, std::string_view text,
                                                       std::size_t from, MatchWork& work) {
    const std::size_t n_states = re.code.size();
    const std::size_t n_slots = static_cast<std::size_t>(re.num_groups) * 2;
    std::vector<PikeThread> cur, next;
    work.charge(n_states);
    std::vector<std::uint32_t> visited(n_states, 0);
    std::uint32_t gen = 1;

    std::vector<PikeThread> stack;
    auto add_thread = [&](std::vector<PikeThread>& list, int start_pc, std::size_t pos,
                          std::vector<std::int64_t> start_slots) -> void {
        stack.clear();
        stack.push_back({start_pc, std::move(start_slots)});
        while (!stack.empty()) {
            auto frame = std::move(stack.back());
            stack.pop_back();
            const int pc = frame.pc;
            work.charge();
            if (pc < 0 || visited[pc] == gen) continue;
            visited[pc] = gen;
            const auto& inst = re.code[pc];
            switch (inst.op) {
                case NfaOp::Jmp:
                    stack.push_back({inst.out1, std::move(frame.slots)});
                    break;
                case NfaOp::Split: {
                    work.charge(frame.slots.size());
                    auto copy = frame.slots;
                    // Push out2 first so out1 is popped and expanded first (leftmost-first priority).
                    stack.push_back({inst.out2, std::move(copy)});
                    stack.push_back({inst.out1, std::move(frame.slots)});
                    break;
                }
                case NfaOp::Bol:
                    if (pos == 0) stack.push_back({inst.out1, std::move(frame.slots)});
                    break;
                case NfaOp::Eol:
                    if (pos == text.size()) stack.push_back({inst.out1, std::move(frame.slots)});
                    break;
                case NfaOp::LineBol:
                    if (pos == 0 || text[pos - 1] == '\n') stack.push_back({inst.out1, std::move(frame.slots)});
                    break;
                case NfaOp::LineEol:
                    if (pos == text.size() || text[pos] == '\n') stack.push_back({inst.out1, std::move(frame.slots)});
                    break;
                case NfaOp::WordBound:
                case NfaOp::NotWordBound: {
                    const bool left_w = pos > 0 && is_word_byte(static_cast<unsigned char>(text[pos - 1]));
                    const bool right_w = pos < text.size() && is_word_byte(static_cast<unsigned char>(text[pos]));
                    const bool is_bound = (left_w != right_w);
                    if ((inst.op == NfaOp::WordBound) == is_bound) {
                        stack.push_back({inst.out1, std::move(frame.slots)});
                    }
                    break;
                }
                case NfaOp::Save:
                    if (inst.class_idx >= 0 && static_cast<std::size_t>(inst.class_idx) < frame.slots.size()) {
                        frame.slots[static_cast<std::size_t>(inst.class_idx)] = static_cast<std::int64_t>(pos);
                    }
                    stack.push_back({inst.out1, std::move(frame.slots)});
                    break;
                default:
                    list.push_back({pc, std::move(frame.slots)});
                    break;
            }
        }
    };

    bool found = false;
    std::vector<std::int64_t> best;

    for (std::size_t pos = from; pos <= text.size();) {
        work.charge();
        auto after = pos;
        const auto scalar = pos < text.size() ? read_scalar(text, after) : 0;
        if (!found) {
            work.charge(n_slots);
            std::vector<std::int64_t> fresh(n_slots, -1);
            fresh[0] = static_cast<std::int64_t>(pos);
            add_thread(cur, re.start, pos, std::move(fresh));
        }
        next.clear();
        ++gen;
        for (auto& th : cur) {
            work.charge();
            const auto& inst = re.code[th.pc];
            if (inst.op == NfaOp::Match) {
                best = std::move(th.slots);
                best[1] = static_cast<std::int64_t>(pos);
                found = true;
                break; // Higher-priority match wins; drop all lower-priority threads.
            }
            if (pos == text.size()) continue;
            bool ok = false;
            if (inst.op == NfaOp::Scalar) ok = (scalar == inst.scalar);
            else if (inst.op == NfaOp::Any) ok = (scalar != '\n');
            else if (inst.op == NfaOp::AnyAll) ok = true;
            else if (inst.op == NfaOp::Class) ok = re.classes[inst.class_idx].test(scalar);
            if (ok) add_thread(next, inst.out1, after, std::move(th.slots));
        }
        cur.swap(next);
        if (pos == text.size() || (found && cur.empty())) break;
        pos = after;
    }

    if (!found) return std::nullopt;
    return best;
}

void append_output(std::string& out, std::string_view segment, MatchWork& work) {
    if (segment.size() > kMaxTextBytes - out.size())
        runtime_error(work.span, "regex replacement output exceeds 16 MiB", "E4099");
    work.charge(segment.size());
    out.append(segment);
}

void expand_template(std::string& out, std::string_view tmpl, const RegexData& re, std::string_view text,
                     const std::vector<std::int64_t>& slots, MatchWork& work) {
    auto append_group = [&](int gid) {
        if (gid < 0 || gid >= re.num_groups) return;
        const auto s = slots[static_cast<std::size_t>(2 * gid)];
        const auto e = slots[static_cast<std::size_t>(2 * gid + 1)];
        if (s >= 0 && e >= s) {
            append_output(out, text.substr(static_cast<std::size_t>(s), static_cast<std::size_t>(e - s)), work);
        }
    };
    for (std::size_t i = 0; i < tmpl.size();) {
        work.charge();
        if (tmpl[i] != '$' || i + 1 >= tmpl.size()) {
            append_output(out, tmpl.substr(i++, 1), work);
            continue;
        }
        const char next = tmpl[i + 1];
        if (next == '$') {
            append_output(out, "$", work);
            i += 2;
        } else if (next == '{') {
            auto close = i + 2;
            while (close < tmpl.size() && tmpl[close] != '}') {
                work.charge();
                ++close;
            }
            if (close == tmpl.size()) {
                append_output(out, tmpl.substr(i++, 1), work);
                continue;
            }
            const auto key = tmpl.substr(i + 2, close - (i + 2));
            bool all_digits = !key.empty();
            for (char c : key) if (c < '0' || c > '9') { all_digits = false; break; }
            if (all_digits) {
                int gid = 0;
                for (char c : key) gid = std::min(1000, gid * 10 + (c - '0'));
                append_group(gid);
            } else {
                auto it = re.named_groups.find(std::string(key));
                if (it != re.named_groups.end()) append_group(it->second);
            }
            i = close + 1;
        } else if (next >= '0' && next <= '9') {
            int gid = next - '0';
            std::size_t step = 2;
            if (i + 2 < tmpl.size() && tmpl[i + 2] >= '0' && tmpl[i + 2] <= '9') {
                int two = gid * 10 + (tmpl[i + 2] - '0');
                if (two < re.num_groups) {
                    gid = two;
                    step = 3;
                }
            }
            append_group(gid);
            i += step;
        } else {
            append_output(out, tmpl.substr(i++, 1), work);
        }
    }
}

Value make_string_slice(const std::vector<std::string>& items) {
    auto storage = managed<std::vector<Value>>();
    storage->reserve(items.size());
    for (const auto& s : items) storage->emplace_back(s);
    return Value(SliceValue{std::move(storage), 0, items.size(), false, "string"});
}

Value make_match_value(const std::shared_ptr<const RegexData>& re, const std::shared_ptr<const std::string>& text,
                       std::vector<std::int64_t> slots) {
    auto m = std::make_shared<RegexMatchData>();
    m->pattern = re;
    m->text = text;
    m->slots = std::move(slots);
    return Value(RegexMatchValue{std::move(m)});
}
} // namespace

Value invoke_regex_standard(const StandardFunction& function, const std::vector<Value>& args,
                            const SourceSpan& span, RuntimeContext* context) {
    task_checkpoint(context, span);
    const auto& op = function.name;
    if (op == "compile" || op == "compile_with") {
        auto* pat = string_data(&args.at(0).data);
        if (!pat) runtime_error(span, "std.regex." + op + " expects string", "E4003");
        RegexFlags flags{};
        if (op == "compile_with") {
            auto* fstr = string_data(&args.at(1).data);
            if (!fstr) runtime_error(span, "std.regex.compile_with expects (string, string)", "E4003");
            for (char c : *fstr) {
                if (c == 'i') flags.icase = true;
                else if (c == 'm') flags.multiline = true;
                else if (c == 's') flags.dotall = true;
                else {
                    return stream_error_result({"regex", "flags", "unsupported regex flag (expected i, m or s)", "", {}},
                                               "std.regex.Pattern", "std.regex.compile_with");
                }
            }
        }
        std::string err;
        if (pat->size() <= kMaxPatternBytes) err = text_utf8_error(*pat);
        auto data = err.empty() ? Compiler(*pat, flags).compile(err) : nullptr;
        if (!data) {
            return stream_error_result({"regex", "syntax", err, "", {}}, "std.regex.Pattern", "std.regex." + op);
        }
        return Value(ResultValue{true, result_box(Value(RegexValue{std::move(data)})),
                                 "std.regex.Pattern", "std.error.Value", true, false});
    }
    if (op == "escape") {
        auto* lit = string_data(&args.at(0).data);
        if (!lit) runtime_error(span, "std.regex.escape expects string", "E4003");
        if (lit->size() > kMaxTextBytes) runtime_error(span, "regex escape input exceeds 16 MiB", "E4099");
        std::string out;
        out.reserve(lit->size());
        for (char c : *lit) {
            switch (c) {
                case '\\': case '.': case '+': case '*': case '?':
                case '(': case ')': case '|': case '[': case ']':
                case '{': case '}': case '^': case '$':
                    out.push_back('\\');
                    break;
                default:
                    break;
            }
            out.push_back(c);
            if (out.size() > kMaxTextBytes) runtime_error(span, "regex escape output exceeds 16 MiB", "E4099");
        }
        return Value(std::move(out));
    }
    if (op == "match_len" || op == "match_group" || op == "match_name" || op == "match_span") {
        auto* mv = get_if<RegexMatchValue>(&args.at(0).data);
        if (!mv || !mv->data) runtime_error(span, "std.regex." + op + " expects Match", "E4003");
        const auto& m = *mv->data;
        const std::int64_t count = static_cast<std::int64_t>(m.slots.size() / 2);
        if (op == "match_len") return Value(count);
        if (op == "match_name") {
            auto* name = string_data(&args.at(1).data);
            if (!name) runtime_error(span, "std.regex.match_name expects (Match, string)", "E4003");
            auto it = m.pattern->named_groups.find(*name);
            if (it == m.pattern->named_groups.end()) return Value{};
            const int gid = it->second;
            const auto s = m.slots[static_cast<std::size_t>(2 * gid)];
            const auto e = m.slots[static_cast<std::size_t>(2 * gid + 1)];
            if (s < 0 || e < s) return Value{};
            return Value(m.text->substr(static_cast<std::size_t>(s), static_cast<std::size_t>(e - s)));
        }
        const auto idx = as_int(args.at(1), span);
        if (idx < 0 || idx >= count) {
            if (op == "match_group") return Value{};
            return make_multi({Value(std::int64_t{0}), Value(std::int64_t{0}), Value(false)});
        }
        const auto s = m.slots[static_cast<std::size_t>(2 * idx)];
        const auto e = m.slots[static_cast<std::size_t>(2 * idx + 1)];
        if (s < 0 || e < s) {
            if (op == "match_group") return Value{};
            return make_multi({Value(std::int64_t{0}), Value(std::int64_t{0}), Value(false)});
        }
        if (op == "match_group") {
            return Value(m.text->substr(static_cast<std::size_t>(s), static_cast<std::size_t>(e - s)));
        }
        return make_multi({Value(s), Value(e), Value(true)});
    }
    if (op == "group_names") {
        auto* rv = get_if<RegexValue>(&args.at(0).data);
        if (!rv || !rv->data) runtime_error(span, "std.regex.group_names expects Pattern", "E4003");
        return make_string_slice(rv->data->group_names);
    }

    auto* rv = get_if<RegexValue>(&args.at(0).data);
    auto* text = string_data(&args.at(1).data);
    if (!rv || !rv->data || !text) runtime_error(span, "std.regex." + op + " expects (Pattern, string, ...)", "E4003");
    if (text->size() > kMaxTextBytes) runtime_error(span, "regex input exceeds 16 MiB", "E4099");
    if (auto invalid = text_utf8_error(*text); !invalid.empty())
        runtime_error(span, invalid, "E4003");
    const std::string_view input = *text;
    const auto& re = *rv->data;
    MatchWork work{context, span};

    if (op == "is_match") {
        return Value(pike_find_from(re, input, 0, work).has_value());
    }
    if (op == "find") {
        auto slots = pike_find_from(re, input, 0, work);
        if (!slots) return Value{};
        const auto s = static_cast<std::size_t>((*slots)[0]);
        const auto e = static_cast<std::size_t>((*slots)[1]);
        return Value(std::string(text->substr(s, e - s)));
    }
    if (op == "captures") {
        auto slots = pike_find_from(re, input, 0, work);
        if (!slots) return Value{};
        auto shared_text = std::make_shared<std::string>(*text);
        return make_match_value(rv->data, shared_text, std::move(*slots));
    }
    if (op == "captures_all") {
        const auto lim = as_int(args.at(2), span);
        auto storage = managed<std::vector<Value>>();
        if (lim == 0) return Value(SliceValue{std::move(storage), 0, 0, false, "std.regex.Match"});
        const std::size_t cap = (lim < 0) ? kMaxMatches : static_cast<std::size_t>(std::min<std::int64_t>(lim, static_cast<std::int64_t>(kMaxMatches)));
        auto shared_text = std::make_shared<std::string>(*text);
        std::size_t pos = 0;
        while (pos <= text->size() && storage->size() < cap) {
            auto slots = pike_find_from(re, input, pos, work);
            if (!slots) break;
            const auto s = static_cast<std::size_t>((*slots)[0]);
            const auto e = static_cast<std::size_t>((*slots)[1]);
            storage->push_back(make_match_value(rv->data, shared_text, std::move(*slots)));
            pos = next_match_start(input, s, e);
        }
        const std::size_t count = storage->size();
        return Value(SliceValue{std::move(storage), 0, count, false, "std.regex.Match"});
    }
    if (op == "find_all") {
        auto* lim = get_if<std::int64_t>(&args.at(2).data);
        if (!lim) runtime_error(span, "std.regex.find_all expects (Pattern, string, int)", "E4003");
        std::size_t cap = (*lim <= 0) ? kMaxMatches : static_cast<std::size_t>(std::min<std::int64_t>(*lim, static_cast<std::int64_t>(kMaxMatches)));
        std::vector<std::string> out;
        std::size_t pos = 0;
        while (pos <= text->size() && out.size() < cap) {
            auto slots = pike_find_from(re, input, pos, work);
            if (!slots) break;
            const auto s = static_cast<std::size_t>((*slots)[0]);
            const auto e = static_cast<std::size_t>((*slots)[1]);
            out.emplace_back(text->substr(s, e - s));
            pos = next_match_start(input, s, e);
        }
        return make_string_slice(out);
    }
    if (op == "replace" || op == "replace_expand" ||
        op == "replace_all" || op == "replace_all_expand") {
        const auto* repl = string_data(&args.at(2).data);
        if (!repl) runtime_error(span, "std.regex." + op + " expects (Pattern, string, string)", "E4003");
        if (repl->size() > kMaxTextBytes)
            runtime_error(span, "regex replacement input exceeds 16 MiB", "E4099");
        if (auto invalid = text_utf8_error(*repl); !invalid.empty())
            runtime_error(span, invalid, "E4003");
        const bool expand = op == "replace_expand" || op == "replace_all_expand";
        const bool all = op == "replace_all" || op == "replace_all_expand";
        std::string out;
        std::size_t copied = 0;
        std::size_t search = 0;
        while (search <= input.size()) {
            auto slots = pike_find_from(re, input, search, work);
            if (!slots) break;
            const auto start = static_cast<std::size_t>((*slots)[0]);
            const auto end = static_cast<std::size_t>((*slots)[1]);
            append_output(out, input.substr(copied, start - copied), work);
            if (expand) expand_template(out, *repl, re, input, *slots, work);
            else append_output(out, *repl, work);
            copied = end;
            if (!all) break;
            search = next_match_start(input, start, end);
        }
        append_output(out, input.substr(copied), work);
        return Value(std::move(out));
    }
    if (op == "split") {
        const auto limit = as_int(args.at(2), span);
        const auto cap = limit <= 0 ? kMaxMatches : static_cast<std::size_t>(
            std::min<std::int64_t>(limit, static_cast<std::int64_t>(kMaxMatches)));
        std::vector<std::string> out;
        std::size_t copied = 0;
        std::size_t search = 0;
        while (out.size() + 1 < cap && search <= input.size()) {
            auto slots = pike_find_from(re, input, search, work);
            if (!slots) break;
            const auto start = static_cast<std::size_t>((*slots)[0]);
            const auto end = static_cast<std::size_t>((*slots)[1]);
            out.emplace_back(input.substr(copied, start - copied));
            copied = end;
            search = next_match_start(input, start, end);
        }
        out.emplace_back(input.substr(copied));
        return make_string_slice(out);
    }
    runtime_error(span, "unknown std.regex function `" + op + "`", "E4001");
}
} // namespace hua
