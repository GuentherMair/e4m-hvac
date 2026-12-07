#include <unity.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <string>

#include "e4m/system/format.hpp"

using e4m::system::format_hex_mac;
using e4m::system::format_mac_suffix;
using e4m::system::format_uptime;
using e4m::system::Mac;

namespace {

struct UptimeCase {
  uint64_t seconds;
  const char* text;
};

// Independent reference: parses "<n>d<n>h<n>m<n>s" back into seconds and
// checks the unit order and ranges, without redoing the formatter's maths.
bool parse_uptime(const std::string& s, uint64_t& total, int& first_unit) {
  uint64_t mult[] = {86400, 3600, 60, 1};
  const char unit[] = {'d', 'h', 'm', 's'};
  size_t pos = 0;
  int last = -1;
  first_unit = -1;
  total = 0;
  while (pos < s.size()) {
    if (s[pos] < '0' || s[pos] > '9') return false;
    uint64_t v = 0;
    size_t digits = 0;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
      v = v * 10 + uint64_t(s[pos] - '0');
      ++pos;
      ++digits;
    }
    if (digits > 1 && s[pos - digits] == '0') return false;  // no padding
    if (pos >= s.size()) return false;
    int u = -1;
    for (int i = 0; i < 4; ++i) {
      if (s[pos] == unit[i]) u = i;
    }
    ++pos;
    if (u <= last) return false;
    if (first_unit < 0) first_unit = u;
    // Units after the first (leading) one must be in range.
    if (u == 1 && v > 23) return false;
    if ((u == 2 || u == 3) && v > 59) return false;
    // Contiguous: no skipped unit after the first.
    if (last >= 0 && u != last + 1) return false;
    last = u;
    total += v * mult[u];
  }
  return last == 3;
}

void test_uptime_table() {
  const UptimeCase cases[] = {
      {0, "0s"},
      {1, "1s"},
      {9, "9s"},
      {10, "10s"},
      {59, "59s"},
      {60, "1m0s"},
      {61, "1m1s"},
      {599, "9m59s"},
      {600, "10m0s"},
      {3599, "59m59s"},
      {3600, "1h0m0s"},
      {3601, "1h0m1s"},
      {3660, "1h1m0s"},
      {86399, "23h59m59s"},
      {86400, "1d0h0m0s"},
      {86401, "1d0h0m1s"},
      {90061, "1d1h1m1s"},
      {273906, "3d4h5m6s"},
      {31536000, "365d0h0m0s"},
      {31622399, "365d23h59m59s"},
  };
  for (const UptimeCase& c : cases) {
    const auto t = format_uptime(c.seconds);
    TEST_ASSERT_EQUAL_STRING(c.text, t.c_str());
    TEST_ASSERT_EQUAL_UINT(std::string(c.text).size(), t.size());
    TEST_ASSERT_EQUAL_STRING(c.text, std::string(t.view()).c_str());
  }
}

// Regression: legacy uptime came from a 32-bit millis() that wrapped after
// 49 d 17 h 2 m 47 s.
void test_uptime_past_the_32_bit_millisecond_wrap() {
  const UptimeCase cases[] = {
      {4294966, "49d17h2m46s"},
      {4294967, "49d17h2m47s"},  // 2^32 ms
      {4294968, "49d17h2m48s"},
      {8589934, "99d10h5m34s"},  // 2 * 2^32 ms
      {12884902, "149d3h8m22s"},
      {1000000000, "11574d1h46m40s"},
      {4294967296ull, "49710d6h28m16s"},  // 2^32 s
      {9223372036854775808ull, "106751991167300d15h30m8s"},
      {UINT64_MAX, "213503982334601d7h0m15s"},
  };
  for (const UptimeCase& c : cases) {
    TEST_ASSERT_EQUAL_STRING(c.text, format_uptime(c.seconds).c_str());
  }
}

void test_uptime_round_trips_every_second_of_two_days_and_at_boundaries() {
  auto check = [](uint64_t s) {
    const auto t = format_uptime(s);
    uint64_t back = 0;
    int first = -1;
    TEST_ASSERT_TRUE_MESSAGE(parse_uptime(std::string(t.view()), back, first),
                             t.c_str());
    TEST_ASSERT_EQUAL_UINT64(s, back);
    // The first unit shown is the largest non-zero one.
    const int expect_first = s >= 86400 ? 0 : s >= 3600 ? 1 : s >= 60 ? 2 : 3;
    TEST_ASSERT_EQUAL_INT_MESSAGE(expect_first, first, t.c_str());
  };
  for (uint64_t s = 0; s < 2 * 86400 + 5; ++s) check(s);

  // Around every 2^32 ms multiple and every unit boundary up to 2^64.
  for (uint64_t k = 1; k < 5000; k += 37) {
    const uint64_t base = k * 4294967ull;
    for (uint64_t d : {uint64_t(0), uint64_t(1), uint64_t(2)}) {
      check(base - d);
      check(base + d);
    }
  }
  for (unsigned bit = 0; bit < 64; ++bit) {
    const uint64_t p = uint64_t(1) << bit;
    check(p - 1);
    check(p);
    check(p + 1);
  }
  check(UINT64_MAX);
  check(UINT64_MAX - 1);
}

void test_uptime_random_values() {
  uint64_t s = 0x9E3779B97F4A7C15ull;
  for (int i = 0; i < 20000; ++i) {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    const uint64_t v = s >> (i % 64);
    const auto t = format_uptime(v);
    uint64_t back = 0;
    int first = -1;
    TEST_ASSERT_TRUE_MESSAGE(parse_uptime(std::string(t.view()), back, first),
                             t.c_str());
    TEST_ASSERT_EQUAL_UINT64(v, back);
    TEST_ASSERT_TRUE(t.size() <= 32);
  }
}

void test_uptime_buffer_is_nul_terminated() {
  const auto t = format_uptime(UINT64_MAX);
  TEST_ASSERT_EQUAL_UINT(23, t.size());
  TEST_ASSERT_EQUAL_CHAR('\0', t.buf[t.size()]);
}

struct MacCase {
  Mac mac;
  const char* plain;
  const char* colon;
  const char* suffix;
};

void test_mac_formats() {
  const MacCase cases[] = {
      {{0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33}, "aabbcc112233",
       "aa:bb:cc:11:22:33", "112233"},
      {{0x00, 0x01, 0x02, 0x03, 0x04, 0x05}, "000102030405",
       "00:01:02:03:04:05", "030405"},
      {{0x7C, 0xDF, 0xA1, 0x00, 0x0A, 0x0B}, "7cdfa1000a0b",
       "7c:df:a1:00:0a:0b", "000a0b"},
      {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, "000000000000",
       "00:00:00:00:00:00", "000000"},
      {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, "ffffffffffff",
       "ff:ff:ff:ff:ff:ff", "ffffff"},
      {{0x0F, 0xF0, 0x10, 0x01, 0xA0, 0x0A}, "0ff01001a00a",
       "0f:f0:10:01:a0:0a", "01a00a"},
  };
  for (const MacCase& c : cases) {
    const auto plain = format_hex_mac(c.mac);
    TEST_ASSERT_EQUAL_STRING(c.plain, plain.c_str());
    TEST_ASSERT_EQUAL_UINT(12, plain.size());
    const auto colon = format_hex_mac(c.mac, ':');
    TEST_ASSERT_EQUAL_STRING(c.colon, colon.c_str());
    TEST_ASSERT_EQUAL_UINT(17, colon.size());
    const auto suffix = format_mac_suffix(c.mac);
    TEST_ASSERT_EQUAL_STRING(c.suffix, suffix.c_str());
    TEST_ASSERT_EQUAL_UINT(6, suffix.size());
  }
}

// Regression: the legacy id printed the last MAC bytes reversed
// ("332211") and without zero padding.
void test_mac_suffix_keeps_network_order_and_padding() {
  const Mac mac = {0xAA, 0xBB, 0xCC, 0x00, 0x02, 0x03};
  TEST_ASSERT_EQUAL_STRING("000203", format_mac_suffix(mac).c_str());
  const Mac mac2 = {0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33};
  TEST_ASSERT_EQUAL_STRING("112233", format_mac_suffix(mac2).c_str());
}

void test_mac_output_is_lowercase_hex_only() {
  const Mac mac = {0xAB, 0xCD, 0xEF, 0x0A, 0xBC, 0xDE};
  const auto t = format_hex_mac(mac);
  for (size_t i = 0; i < t.size(); ++i) {
    const char ch = t.c_str()[i];
    TEST_ASSERT_TRUE((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'));
  }
  TEST_ASSERT_EQUAL_CHAR('\0', t.buf[t.size()]);
}

}  // namespace

void run_format_tests() {
  RUN_TEST(test_uptime_table);
  RUN_TEST(test_uptime_past_the_32_bit_millisecond_wrap);
  RUN_TEST(test_uptime_round_trips_every_second_of_two_days_and_at_boundaries);
  RUN_TEST(test_uptime_random_values);
  RUN_TEST(test_uptime_buffer_is_nul_terminated);
  RUN_TEST(test_mac_formats);
  RUN_TEST(test_mac_suffix_keeps_network_order_and_padding);
  RUN_TEST(test_mac_output_is_lowercase_hex_only);
}
