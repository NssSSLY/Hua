#include "timezone.hpp"
#include "civil_time.hpp"

#include <algorithm>
#include <bit>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace hua {
namespace {
using namespace civil_time;

[[noreturn]] void invalid_zone() {
    throw TimeZoneError{"TIME_ZONE_UNAVAILABLE: invalid or unsupported timezone data"};
}

enum class RuleKind { julian, year_day, month_week_day };
enum class RuleClock { wall, standard, utc };
struct Rule {
    RuleKind kind{};
    int day{}, month{}, week{}, weekday{};
    int at_seconds = 7200;
    RuleClock clock = RuleClock::wall;

    I instant(I year, int standard_offset, int previous_offset) const {
        auto date = days_from_civil(year,1,1);
        if (kind == RuleKind::julian) {
            date += day - 1 + (day >= 60 && leap(year));
        } else if (kind == RuleKind::year_day) {
            date += day;
        } else {
            date = days_from_civil(year,month,1);
            const auto first_weekday = (date + 4) - floor_div(date + 4,7) * 7;
            auto month_day = 1 + (weekday - first_weekday + 7) % 7 + (week - 1) * 7;
            if (month_day > month_days(year,month)) month_day -= 7;
            date += month_day - 1;
        }
        const int offset = clock == RuleClock::utc ? 0 :
                           clock == RuleClock::standard ? standard_offset : previous_offset;
        return date * day_seconds + at_seconds - offset;
    }
};

struct Future {
    int standard{}, daylight{};
    std::optional<Rule> start, end;

    int offset_at(I seconds) const {
        if (!start) return standard;
        const auto year = civil_from_days(floor_div(seconds,day_seconds)).year;
        int offset = standard;
        I latest = std::numeric_limits<I>::min();
        const auto consider = [&](I transition,int after) {
            if (transition <= seconds && transition > latest) {
                latest = transition;
                offset = after;
            }
        };
        for (auto y = year - 1; y <= year + 1; ++y) {
            consider(start->instant(y,standard,standard),daylight);
            consider(end->instant(y,standard,daylight),standard);
        }
        return offset;
    }
};

class Footer {
public:
    explicit Footer(std::string_view text) : rest_(text) {}
    Future parse() {
        name();
        Future future;
        future.standard = -clock_time(24);
        if (rest_.empty()) return future;
        name();
        future.daylight = rest_.starts_with(',') ? future.standard + 3600 : -clock_time(24);
        expect(',');
        future.start = rule();
        expect(',');
        future.end = rule();
        if (!rest_.empty()) invalid_zone();
        return future;
    }

private:
    bool consume(char wanted) {
        if (!rest_.starts_with(wanted)) return false;
        rest_.remove_prefix(1);
        return true;
    }
    void expect(char wanted) { if (!consume(wanted)) invalid_zone(); }
    static bool digit(char c) { return c >= '0' && c <= '9'; }
    static bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
    void name() {
        const bool quoted = consume('<');
        int length = 0;
        while (!rest_.empty()) {
            const auto c = rest_.front();
            if (!letter(c) && (!quoted || (!digit(c) && c != '+' && c != '-'))) break;
            ++length;
            rest_.remove_prefix(1);
        }
        if (length < 3) invalid_zone();
        if (quoted) expect('>');
    }
    int number(int min, int max) {
        if (rest_.empty() || !digit(rest_.front())) invalid_zone();
        int result = 0;
        while (!rest_.empty() && digit(rest_.front())) {
            result = result * 10 + rest_.front() - '0';
            if (result > max) invalid_zone();
            rest_.remove_prefix(1);
        }
        if (result < min) invalid_zone();
        return result;
    }
    int clock_time(int max_hours) {
        const bool negative = consume('-');
        if (!negative) consume('+');
        int total = number(0,max_hours) * 3600;
        if (consume(':')) {
            total += number(0,59) * 60;
            if (consume(':')) total += number(0,59);
        }
        return negative ? -total : total;
    }
    Rule rule() {
        Rule result;
        if (consume('M')) {
            result.kind = RuleKind::month_week_day;
            result.month = number(1,12);
            expect('.');
            result.week = number(1,5);
            expect('.');
            result.weekday = number(0,6);
        } else if (consume('J')) {
            result.kind = RuleKind::julian;
            result.day = number(1,365);
        } else {
            result.kind = RuleKind::year_day;
            result.day = number(0,365);
        }
        if (consume('/')) {
            result.at_seconds = clock_time(167);
            if (consume('s')) result.clock = RuleClock::standard;
            else if (consume('u') || consume('g') || consume('z')) result.clock = RuleClock::utc;
            else consume('w');
        }
        return result;
    }
    std::string_view rest_;
};

struct Transition { I seconds; int offset; };
struct ZoneEntry { std::string_view name; unsigned blob; };
#ifdef _WIN32
struct WindowsZoneEntry { std::string_view key, name; };
#endif
#include "timezone_db.inc"
}

struct TimeZoneData {
    std::vector<Transition> transitions;
    std::vector<int> offsets;
    std::optional<Future> future;
    int initial{};
};

namespace {
class Tzif {
public:
    explicit Tzif(std::string_view bytes) : bytes_(bytes) {}

    TimeZone parse() {
        auto header = read_header();
        int width = 4;
        if (header.version != '\0') {
            const char version = header.version;
            skip(header.block_size(4));
            header = read_header();
            if (header.version != version) invalid_zone();
            width = 8;
        }
        // Hua timestamps model Unix seconds. The normal zoneinfo tree uses no leap table.
        if (header.leaps != 0 || header.block_size(width) > bytes_.size()) invalid_zone();
        auto zone = std::make_shared<TimeZoneData>();
        zone->transitions.reserve(header.times);
        for (unsigned i = 0; i < header.times; ++i) {
            const I seconds = width == 4 ? std::bit_cast<std::int32_t>(u32()) : std::bit_cast<I>(uint(8));
            if (i && seconds <= zone->transitions.back().seconds) invalid_zone();
            zone->transitions.push_back({seconds,0});
        }
        const auto types = read(header.times);
        for (unsigned i = 0; i < header.types; ++i) {
            const auto offset = std::bit_cast<std::int32_t>(u32());
            const unsigned dst = byte();
            const unsigned designation = byte();
            if (offset < -89999 || offset > 93599 || dst > 1 || designation >= header.chars) invalid_zone();
            zone->offsets.push_back(offset);
        }
        zone->initial = zone->offsets.front();
        for (unsigned i = 0; i < header.times; ++i) {
            const auto index = static_cast<unsigned char>(types[i]);
            if (index >= header.types) invalid_zone();
            zone->transitions[i].offset = zone->offsets[index];
        }
        skip(header.chars + header.standard + header.utc);
        if (width == 8) {
            if (bytes_.size() < 2 || bytes_.front() != '\n' || bytes_.back() != '\n') invalid_zone();
            const auto descriptor = bytes_.substr(1,bytes_.size() - 2);
            if (!descriptor.empty()) {
                zone->future = Footer(descriptor).parse();
                zone->offsets.push_back(zone->future->standard);
                if (zone->future->start) zone->offsets.push_back(zone->future->daylight);
            }
        }
        std::sort(zone->offsets.begin(),zone->offsets.end());
        zone->offsets.erase(std::unique(zone->offsets.begin(),zone->offsets.end()),zone->offsets.end());
        return zone;
    }

private:
    struct Header {
        char version;
        unsigned utc, standard, leaps, times, types, chars;
        std::size_t block_size(int width) const {
            return times * (width + 1) + types * 6 + chars + leaps * (width + 4) + standard + utc;
        }
    };
    std::string_view read(std::size_t count) {
        if (count > bytes_.size()) invalid_zone();
        const auto result = bytes_.substr(0,count);
        bytes_.remove_prefix(count);
        return result;
    }
    void skip(std::size_t count) { read(count); }
    unsigned byte() { return static_cast<unsigned char>(read(1).front()); }
    std::uint64_t uint(int width) {
        std::uint64_t value = 0;
        for (unsigned char c : read(width)) value = (value << 8) | c;
        return value;
    }
    std::uint32_t u32() { return static_cast<std::uint32_t>(uint(4)); }
    Header read_header() {
        if (read(4) != "TZif") invalid_zone();
        const auto version = read(1).front();
        if (version != '\0' && version != '2' && version != '3' && version != '4') invalid_zone();
        skip(15);
        Header header{version,u32(),u32(),u32(),u32(),u32(),u32()};
        if (header.types == 0 || header.types > 256 || header.times > 65536 ||
            header.leaps > 65536 || header.chars == 0 || header.chars > 65536 ||
            (header.standard && header.standard != header.types) ||
            (header.utc && header.utc != header.types)) invalid_zone();
        return header;
    }
    std::string_view bytes_;
};

TimeZone fixed_zone(int offset) {
    auto zone = std::make_shared<TimeZoneData>();
    zone->initial = offset;
    zone->offsets.push_back(offset);
    return zone;
}
}

TimeZone time_utc() {
    static const auto utc = fixed_zone(0);
    return utc;
}

TimeZone time_load_zone(std::string_view name) {
    if (name == "UTC") return time_utc();
    const auto* entry = std::lower_bound(std::begin(zone_entries),std::end(zone_entries),name,
        [](const ZoneEntry& zone,std::string_view key) { return zone.name < key; });
    if (entry == std::end(zone_entries) || entry->name != name)
        throw TimeZoneError{"TIME_ZONE_UNKNOWN: unknown IANA timezone"};
    return Tzif(zone_blobs[entry->blob]).parse();
}

TimeZone time_local_zone() {
#ifdef _WIN32
    DYNAMIC_TIME_ZONE_INFORMATION info{};
    if (GetDynamicTimeZoneInformation(&info) == TIME_ZONE_ID_INVALID) invalid_zone();
    if (info.DynamicDaylightTimeDisabled) {
        const auto offset = -(I(info.Bias) + info.StandardBias) * 60;
        if (offset < -89999 || offset > 93599) invalid_zone();
        return fixed_zone(static_cast<int>(offset));
    }
    std::string key;
    for (wchar_t c : info.TimeZoneKeyName) {
        if (!c) break;
        if (c > 127) invalid_zone();
        key.push_back(static_cast<char>(c));
    }
    const auto* entry = std::lower_bound(std::begin(windows_zones),std::end(windows_zones),key,
        [](const WindowsZoneEntry& zone,std::string_view name) { return zone.key < name; });
    if (entry == std::end(windows_zones) || entry->key != key) invalid_zone();
    return time_load_zone(entry->name);
#else
    std::ifstream file("/etc/localtime",std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (length < 44 || length > 4 * 1024 * 1024) invalid_zone();
    std::string bytes(static_cast<std::size_t>(length),'\0');
    if (!file.seekg(0) || !file.read(bytes.data(),static_cast<std::streamsize>(bytes.size()))) invalid_zone();
    return Tzif(bytes).parse();
#endif
}

int time_offset_seconds(const TimeZoneData& zone, std::int64_t unix_ms) {
    const auto seconds = floor_div(unix_ms,1000);
    if (zone.future && (zone.transitions.empty() || seconds > zone.transitions.back().seconds))
        return zone.future->offset_at(seconds);
    const auto transition = std::upper_bound(zone.transitions.begin(),zone.transitions.end(),seconds,
        [](I stamp,const Transition& item) { return stamp < item.seconds; });
    return transition == zone.transitions.begin() ? zone.initial : (transition - 1)->offset;
}

std::span<const int> time_possible_offsets(const TimeZoneData& zone) { return zone.offsets; }
}
