#include "hua/stdlib.hpp"
#include "civil_time.hpp"
#include "timezone.hpp"

#include <array>
#include <cstdlib>

namespace hua {
namespace {
using namespace civil_time;
enum class Field { year, month, day, hour, minute, second, millis, offset, literal };
struct Token {
    Field field;
    std::size_t width;
    std::string literal{};
};
}
struct TimeLayoutData {
    std::vector<Token> tokens;
    std::size_t width{};
    bool has_date{};
};
namespace {
constexpr auto bad_layout = "TIME_LAYOUT: invalid time layout";
constexpr auto bad_text = "TIME_SYNTAX: text does not match time format";
constexpr auto out_of_range = "TIME_RANGE: date, time, or offset outside its range";

[[noreturn]] void fail(const char* message) { throw TimeZoneError{message}; }

Token directive(char c) {
    switch (c) {
        case 'Y': return {Field::year,4};
        case 'm': return {Field::month,2};
        case 'd': return {Field::day,2};
        case 'H': return {Field::hour,2};
        case 'M': return {Field::minute,2};
        case 'S': return {Field::second,2};
        case 'f': return {Field::millis,3};
        case 'z': return {Field::offset,5};
        default: fail(bad_layout);
    }
}

std::shared_ptr<const TimeLayoutData> compile_layout(std::string_view pattern) {
    if (pattern.size() > 65536) fail(bad_layout);
    auto data = std::make_shared<TimeLayoutData>();
    unsigned fields = 0;
    const auto literal = [&](std::string_view text) {
        if (text.empty()) return;
        data->tokens.push_back({Field::literal,text.size(),std::string(text)});
        data->width += text.size();
    };
    while (!pattern.empty()) {
        const auto percent = pattern.find('%');
        literal(pattern.substr(0,percent));
        if (percent == std::string_view::npos) break;
        pattern.remove_prefix(percent + 1);
        if (pattern.empty()) fail(bad_layout);
        if (pattern.starts_with('%')) {
            literal("%");
            pattern.remove_prefix(1);
            continue;
        }
        Token token{};
        if (pattern.starts_with("::z")) {
            token = {Field::offset,9};
            pattern.remove_prefix(3);
        } else if (pattern.starts_with(":z")) {
            token = {Field::offset,6};
            pattern.remove_prefix(2);
        } else {
            token = directive(pattern.front());
            pattern.remove_prefix(1);
        }
        const auto bit = 1u << static_cast<unsigned>(token.field);
        if (fields & bit) fail(bad_layout);
        fields |= bit;
        data->width += token.width;
        data->tokens.push_back(std::move(token));
    }
    data->has_date = (fields & 7u) == 7u;
    return data;
}

void append_digits(std::string& text,I number,std::size_t width) {
    const auto start = text.size();
    text.resize(start + width);
    for (auto i = text.size(); i > start;) {
        text[--i] = static_cast<char>('0' + number % 10);
        number /= 10;
    }
}

void append_offset(std::string& text,int offset,std::size_t width) {
    if (width != 9 && offset % 60 != 0) fail("TIME_OFFSET_PRECISION: offset has nonzero seconds");
    const auto magnitude = std::abs(offset);
    if (magnitude >= day_seconds) fail(out_of_range);
    text.push_back(offset < 0 ? '-' : '+');
    append_digits(text,magnitude / 3600,2);
    if (width != 5) text.push_back(':');
    append_digits(text,magnitude / 60 % 60,2);
    if (width == 9) {
        text.push_back(':');
        append_digits(text,magnitude % 60,2);
    }
}

I numeric_field(std::string_view text) {
    I number = 0;
    for (char digit : text) {
        if (digit < '0' || digit > '9') fail(bad_text);
        number = number * 10 + digit - '0';
    }
    return number;
}

int parse_offset(std::string_view text) {
    if (text.front() != '+' && text.front() != '-') fail(bad_text);
    const auto hour = numeric_field(text.substr(1,2));
    const bool compact = text.size() == 5;
    if (!compact && text[3] != ':') fail(bad_text);
    const auto minute = numeric_field(text.substr(compact ? 3 : 4,2));
    I second = 0;
    if (text.size() == 9) {
        if (text[6] != ':') fail(bad_text);
        second = numeric_field(text.substr(7,2));
    }
    if (hour > 23 || minute > 59 || second > 59) fail(out_of_range);
    return static_cast<int>((text.front() == '-' ? -1 : 1) * (hour * 3600 + minute * 60 + second));
}

struct LocalTime {
    I civil_ms;
    std::optional<int> offset;
};

LocalTime read_layout(std::string_view text,const TimeLayoutData& layout) {
    if (!layout.has_date) fail(bad_layout);
    if (text.size() != layout.width) fail(bad_text);
    std::array<I,7> fields{};
    std::optional<int> offset;
    for (const auto& token : layout.tokens) {
        const auto field = text.substr(0,token.width);
        text.remove_prefix(token.width);
        if (token.field == Field::literal) {
            if (field != token.literal) fail(bad_text);
        } else if (token.field == Field::offset) {
            offset = parse_offset(field);
        } else {
            fields[static_cast<unsigned>(token.field)] = numeric_field(field);
        }
    }
    const Parts parsed{fields[0],fields[1],fields[2],fields[3],fields[4],fields[5],fields[6]};
    if (!valid_parts(parsed)) fail(out_of_range);
    return {unix_from_parts(parsed),offset};
}

std::string write_layout(I local_ms,int offset,const TimeLayoutData& layout) {
    const auto p = parts(local_ms);
    const std::array<I,7> fields{p.year,p.month,p.day,p.hour,p.minute,p.second,p.millis};
    std::string output;
    output.reserve(layout.width);
    for (const auto& token : layout.tokens) {
        if (token.field == Field::literal) output += token.literal;
        else if (token.field == Field::offset) append_offset(output,offset,token.width);
        else append_digits(output,fields[static_cast<unsigned>(token.field)],token.width);
    }
    return output;
}

Value resolve_local(LocalTime local,const TimeZoneData& zone,bool all) {
    std::vector<Value> candidates;
    I instant = 0;
    bool any_match = false;
    bool out_of_calendar = false;
    unsigned count = 0;
    // Offsets are sorted eastward. Reverse traversal gives ascending UTC instants.
    const auto offsets = time_possible_offsets(zone);
    for (auto offset = offsets.rbegin(); offset != offsets.rend(); ++offset) {
        const auto utc = local.civil_ms - static_cast<I>(*offset) * 1000;
        if (time_offset_seconds(zone,utc) != *offset) continue;
        any_match = true;
        if (local.offset && *local.offset != *offset) continue;
        if (!valid_millis(utc)) {
            out_of_calendar = true;
            continue;
        }
        if (all) candidates.emplace_back(utc);
        instant = utc;
        ++count;
    }
    if (!count && out_of_calendar) fail(out_of_range);
    if (!count && any_match) fail("TIME_OFFSET_MISMATCH: offset disagrees with timezone");
    if (all) {
        auto storage = managed<std::vector<Value>>(std::move(candidates));
        return Value(SliceValue{storage,0,storage->size(),false,"int"});
    }
    if (!count) fail("TIME_NONEXISTENT: local time is skipped");
    if (count != 1) fail("TIME_AMBIGUOUS: local time has multiple instants");
    return Value(instant);
}

Value parse_iso8601(std::string_view text) {
    if (text.size() < 16 || text.size() > 40) fail(bad_text);
    const bool extended = text[4] == '-';
    const auto t = extended ? 10u : 8u;
    const auto end_clock = extended ? 19u : 15u;
    if (text.size() <= end_clock || text[t] != 'T') fail(bad_text);
    std::string normalized;
    normalized.reserve(35);
    if (extended) {
        normalized = text.substr(0,end_clock);
    } else {
        normalized.append(text.substr(0,4)).append("-").append(text.substr(4,2)).append("-");
        normalized.append(text.substr(6,2)).append("T").append(text.substr(9,2)).append(":");
        normalized.append(text.substr(11,2)).append(":").append(text.substr(13,2));
    }
    auto tail = text.substr(end_clock);
    if (tail.starts_with('.') || tail.starts_with(',')) {
        tail.remove_prefix(1);
        const auto count = tail.find_first_not_of("0123456789");
        if (count == 0 || count > 9) fail(bad_text);
        normalized.push_back('.');
        normalized.append(tail.substr(0,count));
        tail.remove_prefix(count);
    }
    if (tail == "Z") {
        normalized.push_back('Z');
    } else {
        if (tail.size() != (extended ? 6u : 5u)) fail(bad_text);
        parse_offset(tail);
        normalized.append(tail.substr(0,3)).append(":").append(tail.substr(extended ? 4u : 3u));
    }
    return parse_rfc3339_timestamp(normalized);
}

const std::string& as_text(const Value& value,const SourceSpan& span) {
    const auto* text = string_data(&value.data);
    if (!text) runtime_error(span,"expected string","E4003");
    return *text;
}
const TimeZoneData& as_zone(const Value& value,const SourceSpan& span) {
    const auto* zone = cget_if<TimeZoneValue>(&value.data);
    if (!zone || !zone->data) runtime_error(span,"expected std.time.Zone","E4003");
    return *zone->data;
}
const TimeLayoutData& as_layout(const Value& value,const SourceSpan& span) {
    const auto* layout = cget_if<TimeLayoutValue>(&value.data);
    if (!layout || !layout->data) runtime_error(span,"expected std.time.Layout","E4003");
    return *layout->data;
}
}

Value invoke_zoned_time(const StandardFunction& f,const std::vector<Value>& args,const SourceSpan& span) {
    const auto& name = f.name;
    if (name == "utc") return Value(TimeZoneValue{time_utc()});
    const auto type = type_arguments(f.result,"Result").front();
    const auto ok = [&](Value result) { return standard_result(std::move(result),true,type); };
    try {
        if (name == "load_zone") return ok(Value(TimeZoneValue{time_load_zone(as_text(args[0],span))}));
        if (name == "local_zone") return ok(Value(TimeZoneValue{time_local_zone()}));
        if (name == "compile_layout") return ok(Value(TimeLayoutValue{compile_layout(as_text(args[0],span))}));
        if (name == "parse_iso8601") return parse_iso8601(as_text(args[0],span));
        if (name == "parse_in" || name == "parse_candidates") {
            const auto local = read_layout(as_text(args[0],span),as_layout(args[1],span));
            return ok(resolve_local(local,as_zone(args[2],span),name == "parse_candidates"));
        }
        const auto* timestamp = cget_if<I>(&args[0].data);
        if (!timestamp) runtime_error(span,"expected int","E4003");
        const auto utc = *timestamp;
        if (!valid_millis(utc)) fail(out_of_range);
        const auto offset = time_offset_seconds(as_zone(args.back(),span),utc);
        if (name == "offset_seconds") return ok(Value(static_cast<I>(offset)));
        const auto local = utc + static_cast<I>(offset) * 1000;
        if (!valid_millis(local)) fail(out_of_range);
        if (name == "format_in") return ok(Value(write_layout(local,offset,as_layout(args[1],span))));
        auto output = format_rfc3339_utc(local);
        if (offset != 0) {
            output.pop_back();
            append_offset(output,offset,6);
        }
        return ok(Value(std::move(output)));
    } catch (const TimeZoneError& error) {
        return standard_result(Value(error.message),false,type);
    }
}
}
