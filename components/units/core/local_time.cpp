#include "e4m/units/local_time.hpp"

namespace e4m::units {
namespace {

constexpr const char* kDstTokens[kDstCount] = {"none", "eu", "us", "au", "nz"};

constexpr int64_t kDaySec = 86400;
constexpr int kSunday = 0;

int64_t floor_div(int64_t a, int64_t b) {
  int64_t q = a / b;
  if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
  return q;
}

// Days since 1970-01-01 of a proleptic Gregorian date.
int64_t days_from_civil(int64_t y, int m, int d) {
  y -= m <= 2 ? 1 : 0;
  const int64_t era = floor_div(y, 400);
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

struct Civil {
  int64_t year;
  int month;
  int day;
};

Civil civil_from_days(int64_t z) {
  z += 719468;
  const int64_t era = floor_div(z, 146097);
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  const int d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  const int m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  return {yoe + era * 400 + (m <= 2 ? 1 : 0), m, d};
}

// 0 = Sunday; day 0 (1970-01-01) was a Thursday.
int weekday_of(int64_t days) { return static_cast<int>((days % 7 + 11) % 7); }

// Day number of the first Sunday of the month, then the n-th and the last.
int64_t first_sunday(int64_t y, int m) {
  const int64_t first = days_from_civil(y, m, 1);
  return first + (7 - weekday_of(first) + kSunday) % 7;
}
int64_t nth_sunday(int64_t y, int m, int n) {
  return first_sunday(y, m) + 7 * (n - 1);
}
int64_t last_sunday(int64_t y, int m) {
  const int64_t last = days_from_civil(y, m + 1, 1) - 1;
  return last - weekday_of(last);
}

// UTC second of "hh:mm local" on a day, for a wall clock at offset_min.
int64_t at_local(int64_t day, int hour, int offset_min) {
  return day * kDaySec + hour * 3600 - static_cast<int64_t>(offset_min) * 60;
}

bool dst_active(const TzRule& r, int64_t utc_s) {
  if (r.dst == Dst::None) return false;
  const int std_off = r.offset_min;
  const int sum_off = std_off + 60;
  const int64_t y =
      civil_from_days(floor_div(utc_s + std_off * 60LL, kDaySec)).year;
  int64_t start = 0;
  int64_t end = 0;
  switch (r.dst) {
    case Dst::Eu:  // last Sunday March to last Sunday October, 01:00 UTC
      start = last_sunday(y, 3) * kDaySec + 3600;
      end = last_sunday(y, 10) * kDaySec + 3600;
      return utc_s >= start && utc_s < end;
    case Dst::Us:  // second Sunday March 02:00 to first Sunday November 02:00
      start = at_local(nth_sunday(y, 3, 2), 2, std_off);
      end = at_local(first_sunday(y, 11), 2, sum_off);
      return utc_s >= start && utc_s < end;
    case Dst::Au:  // first Sunday October 02:00 to first Sunday April 03:00
      start = at_local(first_sunday(y, 10), 2, std_off);
      end = at_local(first_sunday(y, 4), 3, sum_off);
      return utc_s >= start || utc_s < end;
    case Dst::Nz:  // last Sunday September 02:00 to first Sunday April 03:00
      start = at_local(last_sunday(y, 9), 2, std_off);
      end = at_local(first_sunday(y, 4), 3, sum_off);
      return utc_s >= start || utc_s < end;
    case Dst::None:
      break;
  }
  return false;
}

}  // namespace

bool tz_valid(int32_t offset_min, int32_t dst) {
  return offset_min >= kTzMinOffsetMin && offset_min <= kTzMaxOffsetMin &&
         offset_min % kTzStepMin == 0 && dst >= 0 && dst < kDstCount;
}

int32_t utc_offset_min(const TzRule& rule, int64_t utc_s) {
  return rule.offset_min + (dst_active(rule, utc_s) ? 60 : 0);
}

LocalTime local_time(const TzRule& rule, int64_t utc_s) {
  const int64_t local = utc_s + utc_offset_min(rule, utc_s) * 60LL;
  const int64_t days = floor_div(local, kDaySec);
  const int64_t rest = local - days * kDaySec;
  const Civil c = civil_from_days(days);
  LocalTime t;
  t.year = static_cast<int32_t>(c.year);
  t.month = static_cast<uint8_t>(c.month);
  t.day = static_cast<uint8_t>(c.day);
  t.hour = static_cast<uint8_t>(rest / 3600);
  t.minute = static_cast<uint8_t>(rest % 3600 / 60);
  t.second = static_cast<uint8_t>(rest % 60);
  t.weekday = static_cast<uint8_t>(weekday_of(days));
  return t;
}

const char* dst_token(Dst d) {
  const auto i = static_cast<size_t>(d);
  return i < static_cast<size_t>(kDstCount) ? kDstTokens[i] : "";
}

std::optional<Dst> parse_dst(std::string_view s) {
  for (int i = 0; i < kDstCount; ++i) {
    const std::string_view t = kDstTokens[i];
    if (t.size() != s.size()) continue;
    bool equal = true;
    for (size_t k = 0; k < s.size() && equal; ++k) {
      const char c = s[k] >= 'A' && s[k] <= 'Z' ? static_cast<char>(s[k] + 32)
                                                : s[k];
      equal = c == t[k];
    }
    if (equal) return static_cast<Dst>(i);
  }
  return std::nullopt;
}

}  // namespace e4m::units
