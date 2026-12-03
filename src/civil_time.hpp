#pragma once

#include <cstdint>

namespace hua::civil_time {
using I = std::int64_t;
inline constexpr I day_ms = 86400000;
inline constexpr I day_seconds = 86400;

// Proleptic Gregorian calendar, with Unix epoch day 0.
// Howard Hinnant's days_from_civil / civil_from_days.
constexpr I days_from_civil(I year, I month, I day) {
    year -= month <= 2;
    const I era = (year >= 0 ? year : year - 399) / 400;
    const I year_of_era = year - era * 400;
    const I day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    const I day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

struct Civil { I year, month, day; };

constexpr Civil civil_from_days(I days) {
    days += 719468;
    const I era = (days >= 0 ? days : days - 146096) / 146097;
    const I day_of_era = days - era * 146097;
    const I year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    const I year = year_of_era + era * 400;
    const I day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const I month_index = (5 * day_of_year + 2) / 153;
    const I day = day_of_year - (153 * month_index + 2) / 5 + 1;
    const I month = month_index + (month_index < 10 ? 3 : -9);
    return {year + (month <= 2), month, day};
}

inline constexpr I min_ms = days_from_civil(1, 1, 1) * day_ms;
inline constexpr I max_ms = days_from_civil(10000, 1, 1) * day_ms - 1;
constexpr bool valid_millis(I millis) { return millis >= min_ms && millis <= max_ms; }
constexpr bool leap(I year) { return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0); }
constexpr I month_days(I year, I month) {
    constexpr I sizes[]{31,28,31,30,31,30,31,31,30,31,30,31};
    return month == 2 && leap(year) ? 29 : sizes[month - 1];
}
constexpr I floor_div(I a, I b) { return a / b - (a % b < 0); } // b is positive.

struct Parts { I year, month, day, hour, minute, second, millis; };

constexpr Parts parts(I millis) {
    const auto days = floor_div(millis, day_ms);
    const auto rest = millis - days * day_ms;
    const auto date = civil_from_days(days);
    return {date.year, date.month, date.day, rest / 3600000, rest / 60000 % 60,
            rest / 1000 % 60, rest % 1000};
}

constexpr bool valid_parts(Parts p) {
    return p.year >= 1 && p.year <= 9999 && p.month >= 1 && p.month <= 12 &&
           p.day >= 1 && p.day <= month_days(p.year,p.month) && p.hour >= 0 && p.hour < 24 &&
           p.minute >= 0 && p.minute < 60 && p.second >= 0 && p.second < 60 &&
           p.millis >= 0 && p.millis < 1000;
}

constexpr I unix_from_parts(Parts p) {
    return days_from_civil(p.year,p.month,p.day) * day_ms + p.hour * 3600000 +
           p.minute * 60000 + p.second * 1000 + p.millis;
}
}
