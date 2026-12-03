#include "hua/regex.hpp"
#include "hua/stream.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace hua {
namespace {
constexpr std::size_t kMaxPatternBytes = 4096;
constexpr std::size_t kMaxNfaStates = 4096;
constexpr std::size_t kMaxTextBytes = 16 * 1024 * 1024;
constexpr std::size_t kMaxMatches = 1000000;
constexpr int kMaxGroups = 64;

enum class NfaOp : std::uint8_t {
    Match,
    Byte,
    Any,          // any byte except '\n'
    AnyAll,       // any byte including '\n' (?s)
    Class,        // 256-bit bitmap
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
    std::uint8_t byte{};
    int out1{-1};
    int out2{-1};
    int class_idx{-1}; // CharClass index for Class, or slot index for Save
};

struct CharClass {
    std::array<std::uint64_t, 4> bits{};
    void set(unsigned char c) { bits[c >> 6] |= (std::uint64_t{1} << (c & 63)); }
    bool test(unsigned char c) const { return (bits[c >> 6] & (std::uint64_t{1} << (c & 63))) != 0; }
    void invert() { for (auto& w : bits) w = ~w; }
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
    if (neg) tmp.invert();
    for (int i = 0; i < 4; ++i) cc.bits[i] |= tmp.bits[i];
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

    std::optional<NfaFrag> emit_byte(unsigned char b) {
        if (flags_.icase && ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z'))) {
            CharClass cc;
            cc.set(b);
            cc.add_icase_ascii();
            int cidx = static_cast<int>(classes_.size());
            classes_.push_back(cc);
            int id = emit({NfaOp::Class, 0, -1, -1, cidx});
            if (id < 0) return std::nullopt;
            return NfaFrag{id, id, id + 1, {{id, false}}};
        }
        int id = emit({NfaOp::Byte, b, -1, -1, -1});
        if (id < 0) return std::nullopt;
        return NfaFrag{id, id, id + 1, {{id, false}}};
    }

    bool parse_escape_byte(unsigned char& out, bool& is_class, char& class_code, bool allow_boundary, int& boundary) {
        is_class = false;
        boundary = 0;
        if (pos_ >= pat_.size()) return fail("trailing backslash in regex");
        char c = pat_[pos_++];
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
                if (negate) cc.invert();
                int cidx = static_cast<int>(classes_.size());
                classes_.push_back(cc);
                int id = emit({NfaOp::Class, 0, -1, -1, cidx});
                if (id < 0) return std::nullopt;
                return NfaFrag{id, id, id + 1, {{id, false}}};
            }
            first = false;
            unsigned char ch = 0;
            bool is_sh = false;
            char sh_code = 0;
            int unused_b = 0;
            if (pat_[pos_] == '\\') {
                ++pos_;
                if (!parse_escape_byte(ch, is_sh, sh_code, false, unused_b)) return std::nullopt;
                if (is_sh) {
                    add_shorthand(cc, sh_code);
                    continue;
                }
            } else {
                ch = static_cast<unsigned char>(pat_[pos_++]);
            }
            if (pos_ + 1 < pat_.size() && pat_[pos_] == '-' && pat_[pos_ + 1] != ']') {
                ++pos_; // skip '-'
                unsigned char hi = 0;
                bool hi_sh = false;
                char hi_code = 0;
                if (pat_[pos_] == '\\') {
                    ++pos_;
                    if (!parse_escape_byte(hi, hi_sh, hi_code, false, unused_b)) return std::nullopt;
                    if (hi_sh) { fail("shorthand class cannot be range endpoint"); return std::nullopt; }
                } else {
                    hi = static_cast<unsigned char>(pat_[pos_++]);
                }
                if (hi < ch) { fail("invalid character range in regex class"); return std::nullopt; }
                for (int c = ch; c <= hi; ++c) cc.set(static_cast<unsigned char>(c));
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
            unsigned char b = 0;
            bool is_sh = false;
            char sh_code = 0;
            int boundary = 0;
            if (!parse_escape_byte(b, is_sh, sh_code, true, boundary)) return std::nullopt;
            if (boundary != 0) {
                int id = emit({boundary > 0 ? NfaOp::WordBound : NfaOp::NotWordBound, 0, -1, -1, -1});
                if (id < 0) return std::nullopt;
                return NfaFrag{id, id, id + 1, {{id, false}}};
            }
            if (is_sh) {
                CharClass cc;
                add_shorthand(cc, sh_code);
                int cidx = static_cast<int>(classes_.size());
                classes_.push_back(cc);
                int id = emit({NfaOp::Class, 0, -1, -1, cidx});
                if (id < 0) return std::nullopt;
                return NfaFrag{id, id, id + 1, {{id, false}}};
            }
            return emit_byte(b);
        }
        if (c == '*' || c == '+' || c == '?') {
            fail("quantifier without preceding atom");
            return std::nullopt;
        }
        ++pos_;
        return emit_byte(static_cast<unsigned char>(c));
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
std::optional<std::vector<std::int64_t>> pike_find_from(const RegexData& re, std::string_view text, std::size_t from) {
    const std::size_t n_states = re.code.size();
    const std::size_t n_slots = static_cast<std::size_t>(re.num_groups) * 2;
    std::vector<PikeThread> cur, next;
    std::vector<std::uint32_t> visited(n_states, 0);
    std::uint32_t gen = 1;

    auto add_thread = [&](auto&& self, std::vector<PikeThread>& list, int pc, std::size_t pos,
                          std::vector<std::int64_t> slots) -> void {
        if (pc < 0 || visited[pc] == gen) return;
        visited[pc] = gen;
        const auto& inst = re.code[pc];
        switch (inst.op) {
            case NfaOp::Jmp:
                self(self, list, inst.out1, pos, std::move(slots));
                return;
            case NfaOp::Split: {
                auto copy = slots;
                self(self, list, inst.out1, pos, std::move(slots));
                self(self, list, inst.out2, pos, std::move(copy));
                return;
            }
            case NfaOp::Bol:
                if (pos == 0) self(self, list, inst.out1, pos, std::move(slots));
                return;
            case NfaOp::Eol:
                if (pos == text.size()) self(self, list, inst.out1, pos, std::move(slots));
                return;
            case NfaOp::LineBol:
                if (pos == 0 || text[pos - 1] == '\n') self(self, list, inst.out1, pos, std::move(slots));
                return;
            case NfaOp::LineEol:
                if (pos == text.size() || text[pos] == '\n') self(self, list, inst.out1, pos, std::move(slots));
                return;
            case NfaOp::WordBound:
            case NfaOp::NotWordBound: {
                const bool left_w = pos > 0 && is_word_byte(static_cast<unsigned char>(text[pos - 1]));
                const bool right_w = pos < text.size() && is_word_byte(static_cast<unsigned char>(text[pos]));
                const bool is_bound = (left_w != right_w);
                if ((inst.op == NfaOp::WordBound) == is_bound) {
                    self(self, list, inst.out1, pos, std::move(slots));
                }
                return;
            }
            case NfaOp::Save:
                if (inst.class_idx >= 0 && static_cast<std::size_t>(inst.class_idx) < slots.size()) {
                    slots[static_cast<std::size_t>(inst.class_idx)] = static_cast<std::int64_t>(pos);
                }
                self(self, list, inst.out1, pos, std::move(slots));
                return;
            default:
                list.push_back({pc, std::move(slots)});
                return;
        }
    };

    bool found = false;
    std::vector<std::int64_t> best;

    for (std::size_t pos = from; pos <= text.size(); ++pos) {
        if (!found) {
            std::vector<std::int64_t> fresh(n_slots, -1);
            fresh[0] = static_cast<std::int64_t>(pos);
            add_thread(add_thread, cur, re.start, pos, std::move(fresh));
        }
        next.clear();
        ++gen;
        for (auto& th : cur) {
            const auto& inst = re.code[th.pc];
            if (inst.op == NfaOp::Match) {
                best = std::move(th.slots);
                best[1] = static_cast<std::int64_t>(pos);
                found = true;
                break; // Higher-priority match wins; drop all lower-priority threads.
            }
            if (pos == text.size()) continue;
            const unsigned char ch = static_cast<unsigned char>(text[pos]);
            bool ok = false;
            if (inst.op == NfaOp::Byte) ok = (ch == inst.byte);
            else if (inst.op == NfaOp::Any) ok = (ch != '\n');
            else if (inst.op == NfaOp::AnyAll) ok = true;
            else if (inst.op == NfaOp::Class) ok = re.classes[inst.class_idx].test(ch);
            if (ok) add_thread(add_thread, next, inst.out1, pos + 1, std::move(th.slots));
        }
        cur.swap(next);
        if (found && cur.empty()) break;
    }

    if (!found) return std::nullopt;
    return best;
}

void expand_template(std::string& out, std::string_view tmpl, const RegexData& re, std::string_view text,
                     const std::vector<std::int64_t>& slots, const SourceSpan& span) {
    auto append_group = [&](int gid) {
        if (gid < 0 || gid >= re.num_groups) return;
        const auto s = slots[static_cast<std::size_t>(2 * gid)];
        const auto e = slots[static_cast<std::size_t>(2 * gid + 1)];
        if (s >= 0 && e >= s) {
            out.append(text.substr(static_cast<std::size_t>(s), static_cast<std::size_t>(e - s)));
        }
    };
    for (std::size_t i = 0; i < tmpl.size();) {
        if (tmpl[i] != '$' || i + 1 >= tmpl.size()) {
            out.push_back(tmpl[i++]);
            continue;
        }
        const char next = tmpl[i + 1];
        if (next == '$') {
            out.push_back('$');
            i += 2;
        } else if (next == '{') {
            const auto close = tmpl.find('}', i + 2);
            if (close == std::string_view::npos) {
                out.push_back(tmpl[i++]);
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
            out.push_back(tmpl[i++]);
        }
        if (out.size() > kMaxTextBytes) runtime_error(span, "regex replace output exceeds 16 MiB", "E4099");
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
                            const SourceSpan& span) {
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
                    return stream_error_result({"regex", "flags", std::string("unsupported regex flag '") + c + "'", "", {}},
                                               "std.regex.Pattern", "std.regex.compile_with");
                }
            }
        }
        std::string err;
        auto data = Compiler(*pat, flags).compile(err);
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
    const auto& re = *rv->data;

    if (op == "is_match") {
        return Value(pike_find_from(re, *text, 0).has_value());
    }
    if (op == "find") {
        auto slots = pike_find_from(re, *text, 0);
        if (!slots) return Value{};
        const auto s = static_cast<std::size_t>((*slots)[0]);
        const auto e = static_cast<std::size_t>((*slots)[1]);
        return Value(std::string(text->substr(s, e - s)));
    }
    if (op == "captures") {
        auto slots = pike_find_from(re, *text, 0);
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
            auto slots = pike_find_from(re, *text, pos);
            if (!slots) break;
            const auto s = static_cast<std::size_t>((*slots)[0]);
            const auto e = static_cast<std::size_t>((*slots)[1]);
            storage->push_back(make_match_value(rv->data, shared_text, std::move(*slots)));
            pos = (e > s) ? e : (e + 1);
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
            auto slots = pike_find_from(re, *text, pos);
            if (!slots) break;
            const auto s = static_cast<std::size_t>((*slots)[0]);
            const auto e = static_cast<std::size_t>((*slots)[1]);
            out.emplace_back(text->substr(s, e - s));
            pos = (e > s) ? e : (e + 1);
        }
        return make_string_slice(out);
    }
    if (op == "replace" || op == "replace_expand") {
        auto* repl = string_data(&args.at(2).data);
        if (!repl) runtime_error(span, "std.regex." + op + " expects (Pattern, string, string)", "E4003");
        auto slots = pike_find_from(re, *text, 0);
        if (!slots) return Value(*text);
        const auto s = static_cast<std::size_t>((*slots)[0]);
        const auto e = static_cast<std::size_t>((*slots)[1]);
        std::string out;
        out.append(text->substr(0, s));
        if (op == "replace_expand") expand_template(out, *repl, re, *text, *slots, span);
        else out.append(*repl);
        out.append(text->substr(e));
        if (out.size() > kMaxTextBytes) runtime_error(span, "regex replace output exceeds 16 MiB", "E4099");
        return Value(std::move(out));
    }
    if (op == "replace_all" || op == "replace_all_expand") {
        auto* repl = string_data(&args.at(2).data);
        if (!repl) runtime_error(span, "std.regex." + op + " expects (Pattern, string, string)", "E4003");
        const bool expand = (op == "replace_all_expand");
        std::string out;
        std::size_t pos = 0;
        while (pos <= text->size()) {
            auto slots = pike_find_from(re, *text, pos);
            if (!slots) {
                out.append(text->substr(pos));
                break;
            }
            const auto s = static_cast<std::size_t>((*slots)[0]);
            const auto e = static_cast<std::size_t>((*slots)[1]);
            out.append(text->substr(pos, s - pos));
            if (expand) expand_template(out, *repl, re, *text, *slots, span);
            else out.append(*repl);
            if (out.size() > kMaxTextBytes) runtime_error(span, "regex replace_all output exceeds 16 MiB", "E4099");
            if (e > s) {
                pos = e;
            } else {
                if (e < text->size()) out.push_back((*text)[e]);
                pos = e + 1;
            }
        }
        return Value(std::move(out));
    }
    if (op == "split") {
        auto* lim = get_if<std::int64_t>(&args.at(2).data);
        if (!lim) runtime_error(span, "std.regex.split expects (Pattern, string, int)", "E4003");
        std::size_t cap = (*lim <= 0) ? kMaxMatches : static_cast<std::size_t>(std::min<std::int64_t>(*lim, static_cast<std::int64_t>(kMaxMatches)));
        std::vector<std::string> out;
        std::size_t pos = 0;
        while (pos <= text->size()) {
            if (out.size() + 1 >= cap) {
                out.emplace_back(text->substr(pos));
                break;
            }
            auto slots = pike_find_from(re, *text, pos);
            if (!slots) {
                out.emplace_back(text->substr(pos));
                break;
            }
            const auto s = static_cast<std::size_t>((*slots)[0]);
            const auto e = static_cast<std::size_t>((*slots)[1]);
            out.emplace_back(text->substr(pos, s - pos));
            pos = (e > s) ? e : (e + 1);
            if (e == s && pos > text->size()) break;
        }
        return make_string_slice(out);
    }
    runtime_error(span, "unknown std.regex function `" + op + "`", "E4001");
}
} // namespace hua
