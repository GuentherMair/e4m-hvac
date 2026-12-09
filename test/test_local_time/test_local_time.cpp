#include <unity.h>

#include <cstdint>
#include <cstdio>

#include "e4m/units/local_time.hpp"

using namespace e4m::units;

void setUp() {}
void tearDown() {}

namespace {

struct Vec {
  Dst dst;
  int16_t standard_min;
  int64_t utc_s;
  int32_t want_min;
};

// zoneinfo (Rome, New York, Sydney, Auckland), 2024-2027 and 2032: the last
// 15-minute step before each offset change and the step at the change.
constexpr Vec kVectors[] = {
    {Dst::Eu, 60, 1711845900LL, 60},
    {Dst::Eu, 60, 1711846800LL, 120},
    {Dst::Eu, 60, 1729989900LL, 120},
    {Dst::Eu, 60, 1729990800LL, 60},
    {Dst::Eu, 60, 1743295500LL, 60},
    {Dst::Eu, 60, 1743296400LL, 120},
    {Dst::Eu, 60, 1761439500LL, 120},
    {Dst::Eu, 60, 1761440400LL, 60},
    {Dst::Eu, 60, 1774745100LL, 60},
    {Dst::Eu, 60, 1774746000LL, 120},
    {Dst::Eu, 60, 1792889100LL, 120},
    {Dst::Eu, 60, 1792890000LL, 60},
    {Dst::Eu, 60, 1806194700LL, 60},
    {Dst::Eu, 60, 1806195600LL, 120},
    {Dst::Eu, 60, 1824943500LL, 120},
    {Dst::Eu, 60, 1824944400LL, 60},
    {Dst::Eu, 60, 1964047500LL, 60},
    {Dst::Eu, 60, 1964048400LL, 120},
    {Dst::Eu, 60, 1982796300LL, 120},
    {Dst::Eu, 60, 1982797200LL, 60},
    {Dst::Us, -300, 1710053100LL, -300},
    {Dst::Us, -300, 1710054000LL, -240},
    {Dst::Us, -300, 1730612700LL, -240},
    {Dst::Us, -300, 1730613600LL, -300},
    {Dst::Us, -300, 1741502700LL, -300},
    {Dst::Us, -300, 1741503600LL, -240},
    {Dst::Us, -300, 1762062300LL, -240},
    {Dst::Us, -300, 1762063200LL, -300},
    {Dst::Us, -300, 1772952300LL, -300},
    {Dst::Us, -300, 1772953200LL, -240},
    {Dst::Us, -300, 1793511900LL, -240},
    {Dst::Us, -300, 1793512800LL, -300},
    {Dst::Us, -300, 1805006700LL, -300},
    {Dst::Us, -300, 1805007600LL, -240},
    {Dst::Us, -300, 1825566300LL, -240},
    {Dst::Us, -300, 1825567200LL, -300},
    {Dst::Us, -300, 1962859500LL, -300},
    {Dst::Us, -300, 1962860400LL, -240},
    {Dst::Us, -300, 1983419100LL, -240},
    {Dst::Us, -300, 1983420000LL, -300},
    {Dst::Au, 600, 1712418300LL, 660},
    {Dst::Au, 600, 1712419200LL, 600},
    {Dst::Au, 600, 1728143100LL, 600},
    {Dst::Au, 600, 1728144000LL, 660},
    {Dst::Au, 600, 1743867900LL, 660},
    {Dst::Au, 600, 1743868800LL, 600},
    {Dst::Au, 600, 1759592700LL, 600},
    {Dst::Au, 600, 1759593600LL, 660},
    {Dst::Au, 600, 1775317500LL, 660},
    {Dst::Au, 600, 1775318400LL, 600},
    {Dst::Au, 600, 1791042300LL, 600},
    {Dst::Au, 600, 1791043200LL, 660},
    {Dst::Au, 600, 1806767100LL, 660},
    {Dst::Au, 600, 1806768000LL, 600},
    {Dst::Au, 600, 1822491900LL, 600},
    {Dst::Au, 600, 1822492800LL, 660},
    {Dst::Au, 600, 1964619900LL, 660},
    {Dst::Au, 600, 1964620800LL, 600},
    {Dst::Au, 600, 1980344700LL, 600},
    {Dst::Au, 600, 1980345600LL, 660},
    {Dst::Nz, 720, 1712411100LL, 780},
    {Dst::Nz, 720, 1712412000LL, 720},
    {Dst::Nz, 720, 1727531100LL, 720},
    {Dst::Nz, 720, 1727532000LL, 780},
    {Dst::Nz, 720, 1743860700LL, 780},
    {Dst::Nz, 720, 1743861600LL, 720},
    {Dst::Nz, 720, 1758980700LL, 720},
    {Dst::Nz, 720, 1758981600LL, 780},
    {Dst::Nz, 720, 1775310300LL, 780},
    {Dst::Nz, 720, 1775311200LL, 720},
    {Dst::Nz, 720, 1790430300LL, 720},
    {Dst::Nz, 720, 1790431200LL, 780},
    {Dst::Nz, 720, 1806759900LL, 780},
    {Dst::Nz, 720, 1806760800LL, 720},
    {Dst::Nz, 720, 1821879900LL, 720},
    {Dst::Nz, 720, 1821880800LL, 780},
    {Dst::Nz, 720, 1964612700LL, 780},
    {Dst::Nz, 720, 1964613600LL, 720},
    {Dst::Nz, 720, 1979732700LL, 720},
    {Dst::Nz, 720, 1979733600LL, 780},
};

TzRule rule(Dst d, int16_t off) { return TzRule{off, d}; }

void test_offsets_match_zoneinfo_around_every_transition() {
  for (const Vec& v : kVectors) {
    const int32_t got = utc_offset_min(rule(v.dst, v.standard_min), v.utc_s);
    char msg[96];
    std::snprintf(msg, sizeof msg, "dst %d at %lld: want %d got %d",
                  static_cast<int>(v.dst), static_cast<long long>(v.utc_s),
                  static_cast<int>(v.want_min), static_cast<int>(got));
    TEST_ASSERT_EQUAL_INT_MESSAGE(v.want_min, got, msg);
  }
}

void test_no_dst_is_the_fixed_offset() {
  TEST_ASSERT_EQUAL_INT(0, utc_offset_min(rule(Dst::None, 0), 1750000000));
  TEST_ASSERT_EQUAL_INT(345, utc_offset_min(rule(Dst::None, 345), 1750000000));
  TEST_ASSERT_EQUAL_INT(-720, utc_offset_min(rule(Dst::None, -720), 1735689600));
}

void test_local_time_fields() {
  // 2026-12-09 12:34:56 UTC, a Wednesday.
  const LocalTime u = local_time(rule(Dst::None, 0), 1796819696);
  TEST_ASSERT_EQUAL_INT(2026, u.year);
  TEST_ASSERT_EQUAL_UINT8(12, u.month);
  TEST_ASSERT_EQUAL_UINT8(9, u.day);
  TEST_ASSERT_EQUAL_UINT8(12, u.hour);
  TEST_ASSERT_EQUAL_UINT8(34, u.minute);
  TEST_ASSERT_EQUAL_UINT8(56, u.second);
  TEST_ASSERT_EQUAL_UINT8(3, u.weekday);
  // Rome in winter: +01:00.
  const LocalTime r = local_time(rule(Dst::Eu, 60), 1796819696);
  TEST_ASSERT_EQUAL_UINT8(13, r.hour);
  TEST_ASSERT_EQUAL_UINT8(9, r.day);
}

void test_local_time_crosses_midnight_and_new_year() {
  // 2026-12-31 23:30 UTC at +01:00 is 2027-01-01 00:30 (a Friday).
  const LocalTime t = local_time(rule(Dst::None, 60), 1798759800);
  TEST_ASSERT_EQUAL_INT(2027, t.year);
  TEST_ASSERT_EQUAL_UINT8(1, t.month);
  TEST_ASSERT_EQUAL_UINT8(1, t.day);
  TEST_ASSERT_EQUAL_UINT8(0, t.hour);
  TEST_ASSERT_EQUAL_UINT8(30, t.minute);
  TEST_ASSERT_EQUAL_UINT8(5, t.weekday);
  // The other way: 2027-01-01 00:30 UTC at -05:00 is 2026-12-31 19:30.
  const LocalTime b = local_time(rule(Dst::None, -300), 1798763400);
  TEST_ASSERT_EQUAL_INT(2026, b.year);
  TEST_ASSERT_EQUAL_UINT8(12, b.month);
  TEST_ASSERT_EQUAL_UINT8(31, b.day);
  TEST_ASSERT_EQUAL_UINT8(19, b.hour);
}

void test_leap_day() {
  // 2028-02-29 12:00 UTC.
  const LocalTime t = local_time(rule(Dst::None, 0), 1835438400);
  TEST_ASSERT_EQUAL_INT(2028, t.year);
  TEST_ASSERT_EQUAL_UINT8(2, t.month);
  TEST_ASSERT_EQUAL_UINT8(29, t.day);
}

void test_southern_dst_spans_new_year() {
  // Sydney 2026-01-15 00:00 UTC is DST (+11), 2026-07-15 is not (+10).
  TEST_ASSERT_EQUAL_INT(660, utc_offset_min(rule(Dst::Au, 600), 1768435200));
  TEST_ASSERT_EQUAL_INT(600, utc_offset_min(rule(Dst::Au, 600), 1784073600));
}

void test_validation() {
  TEST_ASSERT_TRUE(tz_valid(0, 0));
  TEST_ASSERT_TRUE(tz_valid(-720, 4));
  TEST_ASSERT_TRUE(tz_valid(840, 0));
  TEST_ASSERT_TRUE(tz_valid(345, 1));
  TEST_ASSERT_FALSE(tz_valid(-735, 0));
  TEST_ASSERT_FALSE(tz_valid(855, 0));
  TEST_ASSERT_FALSE(tz_valid(10, 0));
  TEST_ASSERT_FALSE(tz_valid(60, 5));
  TEST_ASSERT_FALSE(tz_valid(60, -1));
}

void test_clock_validity() {
  TEST_ASSERT_FALSE(clock_valid(0));
  TEST_ASSERT_FALSE(clock_valid(-1));
  TEST_ASSERT_FALSE(clock_valid(kMinValidEpoch - 1));
  TEST_ASSERT_TRUE(clock_valid(kMinValidEpoch));
}

void test_dst_tokens() {
  const char* want[] = {"none", "eu", "us", "au", "nz"};
  for (int i = 0; i < kDstCount; ++i) {
    const Dst d = static_cast<Dst>(i);
    TEST_ASSERT_EQUAL_STRING(want[i], dst_token(d));
    const auto back = parse_dst(want[i]);
    TEST_ASSERT_TRUE(back.has_value());
    TEST_ASSERT_EQUAL_UINT8(i, static_cast<uint8_t>(*back));
  }
  TEST_ASSERT_EQUAL_STRING("", dst_token(static_cast<Dst>(5)));
  TEST_ASSERT_TRUE(parse_dst("EU").has_value());
  for (const char* bad : {"", "e", "eu ", "europe", "1"}) {
    TEST_ASSERT_FALSE(parse_dst(std::string_view(bad)).has_value());
  }
  TEST_ASSERT_FALSE(parse_dst(std::string_view("none\0x", 6)).has_value());
}

}  // namespace

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_offsets_match_zoneinfo_around_every_transition);
  RUN_TEST(test_no_dst_is_the_fixed_offset);
  RUN_TEST(test_local_time_fields);
  RUN_TEST(test_local_time_crosses_midnight_and_new_year);
  RUN_TEST(test_leap_day);
  RUN_TEST(test_southern_dst_spans_new_year);
  RUN_TEST(test_validation);
  RUN_TEST(test_clock_validity);
  RUN_TEST(test_dst_tokens);
  return UNITY_END();
}
