// std.strings additions of HUA-D038 slice 1 (since 9): searching, splitting, trimming,
// padding, parsing and formatting. Strings are valid UTF-8 by language invariant; offsets
// and lengths are bytes, "width" counts Unicode scalars, whitespace is ASCII (as trim).
// Each call is one host pass with the result sized once; limits follow std.strings.
#include "hua/stdlib.hpp"
#include "hua/detail/text_format.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace hua {
namespace {
using I = std::int64_t;
constexpr std::size_t max_text = 16 * 1024 * 1024, max_items = 1000000;
constexpr const char* blank = " \t\r\n\v\f";

bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }
bool continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }
std::size_t scalars(const std::string& text) {
    std::size_t count = 0;
    for (char c : text) count += !continuation(c);
    return count;
}
std::size_t scalar_end(const std::string& text, std::size_t at) {
    std::size_t next = at + 1;
    while (next < text.size() && continuation(text[next])) ++next;
    return next;
}
void limit_text(std::size_t size, const SourceSpan& span, const char* what) {
    if (size > max_text) runtime_error(span, std::string(what) + " text exceeds 16 MiB", "E4099");
}
Value string_list(std::vector<std::string> values, const SourceSpan& span) {
    if (values.size() > max_items) runtime_error(span, "split item limit exceeded", "E4099");
    auto data = managed<std::vector<Value>>();
    data->reserve(values.size());
    for (auto& value : values) data->emplace_back(std::move(value));
    return Value(SliceValue{data, 0, data->size(), false, "string"});
}
I integer(const Value& value, const SourceSpan& span) { return as_int(value, span); }

// Inserts `separator` every three digits of the integer part of a decimal number.
std::string grouped(const std::string& number, const std::string& separator, const SourceSpan& span) {
    if (!separator.empty() && scalar_end(separator, 0) != separator.size()) runtime_error(span, "group separator must be empty or one Unicode scalar", "E4003");
    const std::size_t first = (!number.empty() && number[0] == '-') ? 1 : 0;
    if (first >= number.size() || number[first] < '0' || number[first] > '9') return number;
    const auto end = std::min(number.find('.'), number.size());
    std::string out = number.substr(0, first);
    for (auto i = first; i < end; ++i) {
        out += number[i];
        if (i + 1 < end && (end - i - 1) % 3 == 0) out += separator;
    }
    out.append(number, end);
    return out;
}
// Byte-wise digit value for bases up to 36, or 36 when the byte is not a digit.
unsigned digit(char c) {
    if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
    if (c >= 'a' && c <= 'z') return static_cast<unsigned>(c - 'a' + 10);
    if (c >= 'A' && c <= 'Z') return static_cast<unsigned>(c - 'A' + 10);
    return 36;
}
}

Value invoke_text_standard(const StandardFunction& f, const std::vector<Value>& args, const SourceSpan& s) {
    const auto& result = type_arguments(f.result, "Result");
    const std::string success = result.empty() ? "" : result[0];
    auto ok = [&](Value v) { return standard_result(std::move(v), true, success); };
    auto err = [&](std::string text) { return standard_result(Value(std::move(text)), false, success); };
    auto text = [&](std::size_t i) -> const std::string& { return hua::string_value(args[i].data); };
    const auto& n = f.name;

    if (n == "from_codepoints") {
        auto items = cget_if<SliceValue>(&args[0].data);
        if (!items) runtime_error(s, "from_codepoints requires an int slice or array", "E4003");
        std::string out;
        out.reserve(std::min<std::size_t>(items->length, max_text));
        for (std::size_t i = 0; i < items->length; ++i) {
            if (!append_utf8(out, integer(sequence_read(*items, i), s))) return err("TEXT_CODEPOINT: invalid Unicode scalar at index " + std::to_string(i));
            limit_text(out.size(), s, "from_codepoints");
        }
        return ok(Value(std::move(out)));
    }
    if (n == "format_int") {
        auto value = integer(args[0], s), base = integer(args[1], s);
        return Value(text_format::format_integer(value, base, s));
    }
    if (n == "format_int_grouped") return Value(grouped(std::to_string(integer(args[0], s)), text(1), s));
    if (n == "format_float" || n == "format_float_grouped") {
        auto value = hua::get<double>(args[0].data);
        auto decimals = integer(args[1], s);
        if (decimals < 0 || decimals > 17) runtime_error(s, "format_float decimals must be 0..17", "E4003");
        // Fixed notation of the exact binary value, ties to even (as printf/round).
        char buffer[400];
        auto done = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed, static_cast<int>(decimals));
        if (done.ec != std::errc()) runtime_error(s, "format_float output exceeds its buffer", "E4099");
        std::string fixed(buffer, done.ptr);
        return Value(n == "format_float" ? std::move(fixed) : grouped(fixed, text(2), s));
    }

    const auto& a = text(0);
    if (n == "is_empty") return Value(a.empty());
    if (n == "trim_start") {
        auto begin = a.find_first_not_of(blank);
        return Value(begin == std::string::npos ? std::string{} : a.substr(begin));
    }
    if (n == "trim_end") {
        auto end = a.find_last_not_of(blank);
        return Value(end == std::string::npos ? std::string{} : a.substr(0, end + 1));
    }
    if (n == "trim_prefix") { const auto& p = text(1); return Value(a.starts_with(p) ? a.substr(p.size()) : a); }
    if (n == "trim_suffix") { const auto& p = text(1); return Value(a.ends_with(p) ? a.substr(0, a.size() - p.size()) : a); }
    if (n == "last_index") {
        const auto& b = text(1);
        if (b.empty()) return Value(static_cast<I>(a.size()));
        auto found = a.rfind(b);
        return Value(found == std::string::npos ? I{-1} : static_cast<I>(found));
    }
    if (n == "count") {
        const auto& b = text(1);
        if (b.empty()) return Value(static_cast<I>(scalars(a) + 1));
        I count = 0;
        for (auto at = a.find(b); at != std::string::npos; at = a.find(b, at + b.size())) ++count;
        return Value(count);
    }
    if (n == "repeat") {
        auto times = integer(args[1], s);
        if (times < 0) runtime_error(s, "repeat count must not be negative", "E4003");
        if (a.empty() || times == 0) return Value(std::string{});
        if (static_cast<std::uint64_t>(times) > max_text / a.size()) runtime_error(s, "repeat text exceeds 16 MiB", "E4099");
        std::string out;
        out.reserve(a.size() * static_cast<std::size_t>(times));
        for (I i = 0; i < times; ++i) out += a;
        return Value(std::move(out));
    }
    if (n == "split_n") {
        const auto& separator = text(1);
        auto limit = integer(args[2], s);
        std::vector<std::string> out;
        if (limit == 0) return string_list(std::move(out), s);
        // Cuts allowed before the remainder; negative means unlimited, as split.
        const auto cuts = limit < 0 ? std::numeric_limits<std::size_t>::max() : static_cast<std::size_t>(limit - 1);
        std::size_t at = 0;
        if (separator.empty()) {
            while (at < a.size()) {
                if (out.size() == cuts) { out.push_back(a.substr(at)); return string_list(std::move(out), s); }
                auto next = scalar_end(a, at);
                out.push_back(a.substr(at, next - at));
                at = next;
                if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
            }
            return string_list(std::move(out), s);
        }
        while (true) {
            auto next = out.size() == cuts ? std::string::npos : a.find(separator, at);
            out.push_back(a.substr(at, next == std::string::npos ? std::string::npos : next - at));
            if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
            if (next == std::string::npos) break;
            at = next + separator.size();
        }
        return string_list(std::move(out), s);
    }
    if (n == "fields") {
        std::vector<std::string> out;
        std::size_t at = 0;
        while (at < a.size()) {
            while (at < a.size() && space(a[at])) ++at;
            if (at == a.size()) break;
            auto end = at;
            while (end < a.size() && !space(a[end])) ++end;
            out.push_back(a.substr(at, end - at));
            if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
            at = end;
        }
        return string_list(std::move(out), s);
    }
    if (n == "lines") {
        std::vector<std::string> out;
        std::size_t at = 0;
        while (at < a.size()) {
            auto end = a.find('\n', at);
            auto stop = end == std::string::npos ? a.size() : end;
            auto length = stop - at;
            if (length > 0 && a[stop - 1] == '\r') --length;
            out.push_back(a.substr(at, length));
            if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
            if (end == std::string::npos) break;
            at = end + 1;
        }
        return string_list(std::move(out), s);
    }
    if (n == "codepoints" || n == "chars") {
        const auto count = scalars(a);
        if (count > max_items) runtime_error(s, n + " item limit exceeded", "E4099");
        auto data = managed<std::vector<Value>>();
        data->reserve(count);
        for (std::size_t at = 0; at < a.size();) {
            const auto end = scalar_end(a, at);
            if (n == "chars") data->emplace_back(a.substr(at, end - at));
            else {
                // Valid by language invariant: the lead byte fixes the length.
                const auto lead = static_cast<unsigned char>(a[at]);
                I scalar = end - at == 1 ? lead : end - at == 2 ? lead & 0x1F : end - at == 3 ? lead & 0x0F : lead & 0x07;
                for (auto i = at + 1; i < end; ++i) scalar = scalar << 6 | (static_cast<unsigned char>(a[i]) & 0x3F);
                data->emplace_back(scalar);
            }
            at = end;
        }
        return Value(SliceValue{data, 0, data->size(), false, n == "chars" ? "string" : "int"});
    }
    if (n == "slice_runes") {
        const auto start = integer(args[1], s), end = integer(args[2], s);
        if (start < 0 || end < start) return err("string rune slice bounds are invalid");
        std::size_t at = 0, first = 0;
        for (I seen = 0; seen < end; ++seen) {
            if (seen == start) first = at;
            if (at >= a.size()) return err("string rune slice bounds are invalid");
            at = scalar_end(a, at);
        }
        if (start == end) first = at;
        return ok(Value(a.substr(first, at - first)));
    }
    if (n == "pad_left" || n == "pad_right" || n == "center") {
        auto width = integer(args[1], s);
        const auto& fill = text(2);
        if (width < 0) runtime_error(s, "pad width must not be negative", "E4003");
        if (fill.empty() || scalar_end(fill, 0) != fill.size()) runtime_error(s, "pad fill must be exactly one Unicode scalar", "E4003");
        auto have = scalars(a);
        if (have >= static_cast<std::uint64_t>(width)) return Value(a);
        auto missing = static_cast<std::size_t>(width) - have;
        if (missing > (max_text - a.size()) / fill.size()) runtime_error(s, "pad text exceeds 16 MiB", "E4099");
        std::string out;
        out.reserve(a.size() + missing * fill.size());
        const auto before = n == "pad_left" ? missing : n == "center" ? missing / 2 : 0;
        for (std::size_t i = 0; i < before; ++i) out += fill;
        out += a;
        for (std::size_t i = before; i < missing; ++i) out += fill;
        return Value(std::move(out));
    }
    if (n == "replace_n") {
        const auto& before = text(1);
        const auto& after = text(2);
        auto limit = integer(args[3], s);
        if (before.empty() || limit == 0) return Value(a);
        std::string out;
        std::size_t at = 0;
        I done = 0;
        while (limit < 0 || done < limit) {
            auto next = a.find(before, at);
            if (next == std::string::npos) break;
            out.append(a, at, next - at);
            out += after;
            limit_text(out.size(), s, "replace");
            at = next + before.size();
            ++done;
        }
        out.append(a, at, std::string::npos);
        limit_text(out.size(), s, "replace");
        return Value(std::move(out));
    }
    if (n == "parse_int") {
        auto base = integer(args[1], s);
        if (base < 2 || base > 36) runtime_error(s, "parse_int base must be 2..36", "E4003");
        std::size_t at = 0;
        bool negative = false;
        if (at < a.size() && (a[at] == '+' || a[at] == '-')) { negative = a[at] == '-'; ++at; }
        if (at == a.size()) return err("PARSE_SYNTAX: no digits in integer text");
        // Accumulate the magnitude unsigned so -9223372036854775808 parses exactly.
        const std::uint64_t bound = negative ? std::uint64_t{1} << 63 : static_cast<std::uint64_t>(std::numeric_limits<I>::max());
        std::uint64_t magnitude = 0;
        bool overflow = false;
        for (; at < a.size(); ++at) {
            auto value = digit(a[at]);
            if (value >= static_cast<unsigned>(base)) return err("PARSE_SYNTAX: invalid digit for base " + std::to_string(base));
            if (!overflow && magnitude > (bound - value) / static_cast<std::uint64_t>(base)) overflow = true;
            if (!overflow) magnitude = magnitude * static_cast<std::uint64_t>(base) + value;
        }
        if (overflow) return err("PARSE_RANGE: integer is outside int64");
        if (!negative) return ok(Value(static_cast<I>(magnitude)));
        return ok(Value(magnitude == (std::uint64_t{1} << 63) ? std::numeric_limits<I>::min() : -static_cast<I>(magnitude)));
    }
    if (n == "parse_float") {
        std::size_t at = 0;
        if (at < a.size() && a[at] == '+') ++at;
        // Decimal digits with optional fraction and exponent only; no inf/nan/hex forms.
        std::size_t i = at;
        if (at == 0 && i < a.size() && a[i] == '-') ++i;  // at most one sign
        bool digits = false;
        while (i < a.size() && a[i] >= '0' && a[i] <= '9') { ++i; digits = true; }
        if (i < a.size() && a[i] == '.') { ++i; while (i < a.size() && a[i] >= '0' && a[i] <= '9') { ++i; digits = true; } }
        if (!digits) return err("PARSE_SYNTAX: invalid float text");
        if (i < a.size() && (a[i] == 'e' || a[i] == 'E')) {
            ++i;
            if (i < a.size() && (a[i] == '+' || a[i] == '-')) ++i;
            bool exponent = false;
            while (i < a.size() && a[i] >= '0' && a[i] <= '9') { ++i; exponent = true; }
            if (!exponent) return err("PARSE_SYNTAX: invalid float exponent");
        }
        if (i != a.size()) return err("PARSE_SYNTAX: invalid float text");
        double value{};
        auto done = std::from_chars(a.data() + at, a.data() + a.size(), value);
        if (done.ec == std::errc::result_out_of_range) {
            // Overflow is a range error; underflow rounds to the nearest value (0 or subnormal).
            std::string copy(a, at);
            value = std::strtod(copy.c_str(), nullptr);
            if (!std::isfinite(value)) return err("PARSE_RANGE: float is outside the finite range");
            return ok(Value(value));
        }
        if (done.ec != std::errc() || done.ptr != a.data() + a.size()) return err("PARSE_SYNTAX: invalid float text");
        if (!std::isfinite(value)) return err("PARSE_RANGE: float is outside the finite range");
        return ok(Value(value));
    }
    if (n == "format") {
        const auto& items = cget<SliceValue>(args[1].data);
        std::string out, problem;
        std::size_t next = 0;
        auto resolve = [&](std::string_view key) -> const std::string* {
            std::size_t index = next;
            if (key.empty()) ++next;
            else {
                std::uint64_t value = 0;
                for (char c : key) {
                    if (c < '0' || c > '9') { problem = "FORMAT_ARGS: placeholder must be {} or {index}"; return nullptr; }
                    value = value * 10 + static_cast<unsigned>(c - '0');
                    if (value > max_items) { problem = "FORMAT_ARGS: placeholder index out of range"; return nullptr; }
                }
                index = static_cast<std::size_t>(value);
            }
            if (index >= items.length) { problem = "FORMAT_ARGS: placeholder index out of range"; return nullptr; }
            return &hua::string_value((*items.storage)[items.start + index].data);
        };
        if (!text_format::expand_placeholders(a, out, problem, s, resolve)) return err(problem);
        limit_text(out.size(), s, "format");
        return ok(Value(std::move(out)));
    }
    if (n == "template") {
        const auto& values = hua::get<MapValue>(args[1].data);
        std::string out, problem;
        auto resolve = [&](std::string_view key) -> const std::string* {
            auto found = values.data->entries.find(map_key(values, Value(std::string(key)), s));
            if (found == values.data->entries.end()) { problem = "FORMAT_ARGS: missing template key " + std::string(key); return nullptr; }
            return &hua::string_value(found->second.data);
        };
        if (!text_format::expand_placeholders(a, out, problem, s, resolve)) return err(problem);
        limit_text(out.size(), s, "template");
        return ok(Value(std::move(out)));
    }
    if (n == "cut" || n == "cut_last") {
        const auto& sep = text(1);
        if (sep.empty()) {
            return n == "cut"
                ? make_multi({Value(std::string{}), Value(a), Value(true)})
                : make_multi({Value(a), Value(std::string{}), Value(true)});
        }
        const auto at = n == "cut" ? a.find(sep) : a.rfind(sep);
        if (at == std::string::npos) return make_multi({Value(a), Value(std::string{}), Value(false)});
        return make_multi({Value(a.substr(0, at)), Value(a.substr(at + sep.size())), Value(true)});
    }
    if (n == "strip_prefix") {
        const auto& p = text(1);
        return a.starts_with(p) ? Value(a.substr(p.size())) : Value{};
    }
    if (n == "strip_suffix") {
        const auto& p = text(1);
        return a.ends_with(p) ? Value(a.substr(0, a.size() - p.size())) : Value{};
    }
    if (n == "rsplit" || n == "rsplit_n") {
        const auto& sep = text(1);
        std::size_t cuts = std::numeric_limits<std::size_t>::max();
        if (n == "rsplit_n") {
            const auto limit = integer(args[2], s);
            if (limit <= 0) return string_list({}, s);
            if (limit == 1) return string_list({a}, s);
            cuts = static_cast<std::size_t>(limit - 1);
        }
        std::vector<std::string> out;
        if (sep.empty()) {
            if (auto invalid = text_utf8_error(a); !invalid.empty()) runtime_error(s, invalid, "E4003");
            if (a.empty()) return string_list(std::move(out), s);
            std::size_t end = a.size();
            while (end > 0 && out.size() < cuts) {
                std::size_t start = end - 1;
                while (start > 0 && continuation(a[start])) --start;
                out.push_back(a.substr(start, end - start));
                if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
                end = start;
            }
            if (end > 0) {
                out.push_back(a.substr(0, end));
                if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
            }
            std::reverse(out.begin(), out.end());
            return string_list(std::move(out), s);
        }
        std::size_t end = a.size();
        while (out.size() < cuts && end >= sep.size()) {
            const auto found = a.rfind(sep, end - sep.size());
            if (found == std::string::npos) break;
            out.push_back(a.substr(found + sep.size(), end - (found + sep.size())));
            if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
            end = found;
        }
        out.push_back(a.substr(0, end));
        if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
        std::reverse(out.begin(), out.end());
        return string_list(std::move(out), s);
    }
    if (n == "splitlines") {
        const bool keep_ends = hua::get<bool>(args[1].data);
        std::vector<std::string> out;
        std::size_t at = 0;
        while (at < a.size()) {
            std::size_t i = at;
            while (i < a.size() && a[i] != '\n' && a[i] != '\r') ++i;
            if (i < a.size()) {
                const std::size_t sep_len = (a[i] == '\r' && i + 1 < a.size() && a[i + 1] == '\n') ? 2 : 1;
                out.push_back(a.substr(at, keep_ends ? (i + sep_len - at) : (i - at)));
                at = i + sep_len;
            } else {
                out.push_back(a.substr(at));
                at = a.size();
            }
            if (out.size() > max_items) runtime_error(s, "split item limit exceeded", "E4099");
        }
        return string_list(std::move(out), s);
    }
    if (n == "trim_chars" || n == "trim_start_chars" || n == "trim_end_chars") {
        const auto& cutset = text(1);
        if (auto invalid = text_utf8_error(a); !invalid.empty()) runtime_error(s, invalid, "E4003");
        if (auto invalid = text_utf8_error(cutset); !invalid.empty()) runtime_error(s, invalid, "E4003");
        if (a.empty() || cutset.empty()) return Value(a);
        auto decode = [](const std::string& text, std::size_t at, std::size_t end) -> std::uint32_t {
            const auto lead = static_cast<unsigned char>(text[at]);
            std::uint32_t cp = end - at == 1 ? lead : end - at == 2 ? lead & 0x1F : end - at == 3 ? lead & 0x0F : lead & 0x07;
            for (std::size_t i = at + 1; i < end; ++i) cp = (cp << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
            return cp;
        };
        bool ascii_cut[128]{};
        std::vector<std::uint32_t> wide_cut;
        for (std::size_t at = 0; at < cutset.size();) {
            const auto end = scalar_end(cutset, at);
            const auto cp = decode(cutset, at, end);
            if (cp < 128) ascii_cut[cp] = true;
            else wide_cut.push_back(cp);
            at = end;
        }
        std::sort(wide_cut.begin(), wide_cut.end());
        wide_cut.erase(std::unique(wide_cut.begin(), wide_cut.end()), wide_cut.end());
        auto matches = [&](std::uint32_t cp) -> bool {
            return cp < 128 ? ascii_cut[cp] : std::binary_search(wide_cut.begin(), wide_cut.end(), cp);
        };
        std::size_t start = 0, end = a.size();
        if (n != "trim_end_chars") {
            while (start < end) {
                const auto next = scalar_end(a, start);
                if (!matches(decode(a, start, next))) break;
                start = next;
            }
        }
        if (n != "trim_start_chars") {
            while (end > start) {
                std::size_t prev = end - 1;
                while (prev > start && continuation(a[prev])) --prev;
                if (!matches(decode(a, prev, end))) break;
                end = prev;
            }
        }
        return Value(a.substr(start, end - start));
    }
    if (n == "is_blank") {
        for (char c : a) if (!space(c)) return Value(false);
        return Value(true);
    }
    if (n == "is_ascii") {
        for (unsigned char c : a) if (c >= 0x80) return Value(false);
        return Value(true);
    }
    if (n == "is_ascii_digit") {
        if (a.empty()) return Value(false);
        for (unsigned char c : a) if (c < '0' || c > '9') return Value(false);
        return Value(true);
    }
    if (n == "is_ascii_alpha") {
        if (a.empty()) return Value(false);
        for (unsigned char c : a) if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) return Value(false);
        return Value(true);
    }
    if (n == "is_ascii_alnum") {
        if (a.empty()) return Value(false);
        for (unsigned char c : a) if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) return Value(false);
        return Value(true);
    }
    if (n == "reverse_runes") {
        if (auto invalid = text_utf8_error(a); !invalid.empty()) return err(invalid);
        std::string out;
        out.reserve(a.size());
        std::size_t end = a.size();
        while (end > 0) {
            std::size_t start = end - 1;
            while (start > 0 && continuation(a[start])) --start;
            out.append(a, start, end - start);
            end = start;
        }
        return ok(Value(std::move(out)));
    }
    runtime_error(s, "unknown standard function", "E4003");
}
}
