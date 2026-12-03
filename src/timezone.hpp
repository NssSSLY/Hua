#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hua {
struct TimeZoneData;
struct Value;
struct StandardFunction;
struct SourceSpan;
using TimeZone = std::shared_ptr<const TimeZoneData>;

struct TimeZoneError { const char* message; };

TimeZone time_utc();
TimeZone time_load_zone(std::string_view name);
TimeZone time_local_zone();
int time_offset_seconds(const TimeZoneData&, std::int64_t unix_ms);
std::span<const int> time_possible_offsets(const TimeZoneData&);

Value parse_rfc3339_timestamp(const std::string&);
Value invoke_zoned_time(const StandardFunction&,const std::vector<Value>&,const SourceSpan&);
}
