#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

// Local time from a UTC offset and one of four daylight-saving rules. Pure:
// no tz database, no libc time zone, so the web UI can list the offsets and
// the firmware stays small.
namespace e4m::units {

enum class Dst : uint8_t { None, Eu, Us, Au, Nz };

constexpr int32_t kTzMinOffsetMin = -720;
constexpr int32_t kTzMaxOffsetMin = 840;
constexpr int32_t kTzStepMin = 15;
constexpr int32_t kDstCount = 5;

// Lower-case rule names for the settings text ("none", "eu", ...); empty
// for an out-of-range value. Parsing is case-insensitive.
const char* dst_token(Dst d);
std::optional<Dst> parse_dst(std::string_view s);

// Standard-time offset east of UTC in minutes; the rule adds 60 in summer.
struct TzRule {
  int16_t offset_min = 0;
  Dst dst = Dst::None;
};

// Offset in range and a multiple of kTzStepMin, rule one of the five.
bool tz_valid(int32_t offset_min, int32_t dst);

// Offset in force at that instant, daylight saving included.
int32_t utc_offset_min(const TzRule& rule, int64_t utc_s);

struct LocalTime {
  int32_t year = 1970;
  uint8_t month = 1;    // 1..12
  uint8_t day = 1;      // 1..31
  uint8_t hour = 0;
  uint8_t minute = 0;
  uint8_t second = 0;
  uint8_t weekday = 4;  // 0 = Sunday
};
LocalTime local_time(const TzRule& rule, int64_t utc_s);

// The clock counts from 1970 until SNTP sets it: anything before 2024 is
// "not set".
constexpr int64_t kMinValidEpoch = 1704067200;
inline bool clock_valid(int64_t utc_s) { return utc_s >= kMinValidEpoch; }

}  // namespace e4m::units
