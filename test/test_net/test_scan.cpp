#include <unity.h>

#include <string>
#include <string_view>
#include <vector>

#include "e4m/net/scan.hpp"
#include "e4m/types.hpp"
#include "suites.hpp"

using namespace e4m::net;

namespace {

constexpr uint64_t kSec = 1000000ull;

RawScanEntry raw(std::string_view ssid, int8_t rssi, bool secure = true) {
  RawScanEntry e;
  e.ssid_len = static_cast<uint8_t>(ssid.size());
  for (size_t i = 0; i < ssid.size() && i < e.ssid.size(); ++i)
    e.ssid[i] = static_cast<uint8_t>(ssid[i]);
  e.rssi = rssi;
  e.secure = secure;
  return e;
}

std::string at(const ScanResult& r, size_t i) {
  return std::string(r.items[i].ssid.view());
}

void test_sorted_by_rssi_descending() {
  const std::vector<RawScanEntry> in = {raw("weak", -80), raw("strong", -40),
                                        raw("mid", -60)};
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_EQUAL_UINT8(3, r.count);
  TEST_ASSERT_EQUAL_STRING("strong", at(r, 0).c_str());
  TEST_ASSERT_EQUAL_STRING("mid", at(r, 1).c_str());
  TEST_ASSERT_EQUAL_STRING("weak", at(r, 2).c_str());
  TEST_ASSERT_EQUAL_INT8(-40, r.items[0].rssi);
}

void test_duplicates_collapse_keeping_strongest() {
  const std::vector<RawScanEntry> in = {
      raw("net", -70, true), raw("net", -50, false), raw("net", -60, true),
      raw("other", -65)};
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_EQUAL_UINT8(2, r.count);
  TEST_ASSERT_EQUAL_STRING("net", at(r, 0).c_str());
  TEST_ASSERT_EQUAL_INT8(-50, r.items[0].rssi);
  TEST_ASSERT_FALSE(r.items[0].secure);  // flag of the strongest entry
  TEST_ASSERT_EQUAL_STRING("other", at(r, 1).c_str());
}

void test_duplicate_is_case_sensitive() {
  const std::vector<RawScanEntry> in = {raw("Net", -50), raw("net", -60)};
  TEST_ASSERT_EQUAL_UINT8(2, process_scan(in.data(), in.size()).count);
}

void test_equal_rssi_duplicate_prefers_secure_regardless_of_order() {
  const std::vector<RawScanEntry> a = {raw("x", -50, false), raw("x", -50, true)};
  const std::vector<RawScanEntry> b = {raw("x", -50, true), raw("x", -50, false)};
  TEST_ASSERT_TRUE(process_scan(a.data(), a.size()).items[0].secure);
  TEST_ASSERT_TRUE(process_scan(b.data(), b.size()).items[0].secure);
}

void test_equal_rssi_orders_by_ssid() {
  const std::vector<RawScanEntry> in = {raw("b", -50), raw("a", -50), raw("c", -50)};
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_EQUAL_STRING("a", at(r, 0).c_str());
  TEST_ASSERT_EQUAL_STRING("b", at(r, 1).c_str());
  TEST_ASSERT_EQUAL_STRING("c", at(r, 2).c_str());
}

void test_hidden_and_invalid_ssids_dropped() {
  const std::string nul_inside("ab\0cd", 5);
  const std::string ctrl("a\tb");
  const std::string del("a\x7f");
  const std::string bad_utf8("\xff\xfe");
  const std::string overlong("\xc0\xaf");
  const std::string truncated("abc\xe2\x82");
  const std::string surrogate("\xed\xa0\x80");
  RawScanEntry zeros;  // hidden SSID: length set, bytes zero
  zeros.ssid_len = 7;
  zeros.rssi = -30;
  RawScanEntry too_long = raw("x", -30);
  too_long.ssid_len = 33;  // lies about its length
  const std::vector<RawScanEntry> in = {
      raw("", -30),          raw(nul_inside, -30), raw(ctrl, -30),
      raw(del, -30),         raw(bad_utf8, -30),   raw(overlong, -30),
      raw(truncated, -30),   raw(surrogate, -30),  zeros,
      too_long,              raw("ok", -90),       raw("caf\xc3\xa9", -80)};
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_EQUAL_UINT8(2, r.count);
  TEST_ASSERT_EQUAL_STRING("caf\xc3\xa9", at(r, 0).c_str());
  TEST_ASSERT_EQUAL_STRING("ok", at(r, 1).c_str());
}

void test_ssid_max_length_32_kept() {
  const std::string s32(32, 'z');
  const std::vector<RawScanEntry> in = {raw(s32, -50)};
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_EQUAL_UINT8(1, r.count);
  TEST_ASSERT_EQUAL_UINT32(32, r.items[0].ssid.view().size());
}

void test_utf8_sequences_cut_at_the_32_byte_buffer_end() {
  const std::string cut2 = std::string(31, 'a') + "\xc3";
  const std::string cut3 = std::string(30, 'a') + "\xe2\x82";
  const std::string cut4 = std::string(29, 'a') + "\xf0\x9f\x98";
  const std::string whole4 = std::string(28, 'a') + "\xf0\x9f\x98\x80";
  const std::vector<RawScanEntry> in = {raw(cut2, -40), raw(cut3, -41),
                                        raw(cut4, -42), raw(whole4, -43)};
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_EQUAL_UINT8(1, r.count);
  TEST_ASSERT_EQUAL_UINT32(32, r.items[0].ssid.view().size());
}

void test_limited_to_20_strongest() {
  std::vector<RawScanEntry> in;
  for (int i = 0; i < 25; ++i)
    in.push_back(raw("n" + std::to_string(i), static_cast<int8_t>(-30 - i)));
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_EQUAL_UINT8(20, r.count);
  TEST_ASSERT_EQUAL_STRING("n0", at(r, 0).c_str());
  TEST_ASSERT_EQUAL_STRING("n19", at(r, 19).c_str());
}

void test_limit_boundaries_19_20_21() {
  for (size_t n : {19u, 20u, 21u}) {
    std::vector<RawScanEntry> in;
    for (size_t i = 0; i < n; ++i)
      in.push_back(raw("n" + std::to_string(i), static_cast<int8_t>(-30 - i)));
    const ScanResult r = process_scan(in.data(), in.size());
    TEST_ASSERT_EQUAL_UINT8(n > 20 ? 20 : n, r.count);
  }
}

void test_weak_duplicate_of_evicted_entry_does_not_resurrect() {
  // 20 strong entries, then a weak "late" seen twice, strong one afterwards.
  std::vector<RawScanEntry> in;
  for (int i = 0; i < 20; ++i)
    in.push_back(raw("s" + std::to_string(i), static_cast<int8_t>(-30 - i)));
  in.push_back(raw("late", -95));
  in.push_back(raw("late", -20));
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_EQUAL_UINT8(20, r.count);
  TEST_ASSERT_EQUAL_STRING("late", at(r, 0).c_str());
  TEST_ASSERT_EQUAL_INT8(-20, r.items[0].rssi);
  TEST_ASSERT_EQUAL_STRING("s18", at(r, 19).c_str());
}

void test_empty_and_null_input() {
  TEST_ASSERT_EQUAL_UINT8(0, process_scan(nullptr, 0).count);
  const RawScanEntry one = raw("a", -1);
  TEST_ASSERT_EQUAL_UINT8(0, process_scan(&one, 0).count);
}

void test_huge_input_is_bounded() {
  std::vector<RawScanEntry> in;
  for (int i = 0; i < 1000; ++i)
    in.push_back(raw("n" + std::to_string(i % 300), static_cast<int8_t>(-(i % 100))));
  const ScanResult r = process_scan(in.data(), in.size());
  TEST_ASSERT_TRUE(r.count <= 20);
  for (size_t i = 1; i < r.count; ++i)
    TEST_ASSERT_TRUE(r.items[i - 1].rssi >= r.items[i].rssi);
}

void test_limiter_allows_one_per_five_seconds() {
  ScanLimiter l;
  TEST_ASSERT_TRUE(l.try_start(0));
  TEST_ASSERT_FALSE(l.try_start(0));
  TEST_ASSERT_FALSE(l.try_start(5 * kSec - 1));
  TEST_ASSERT_EQUAL_UINT64(1, l.retry_after_us(5 * kSec - 1));
  TEST_ASSERT_TRUE(l.try_start(5 * kSec));
  TEST_ASSERT_FALSE(l.try_start(5 * kSec + 1));
  TEST_ASSERT_EQUAL_UINT64(5 * kSec - 1, l.retry_after_us(5 * kSec + 1));
  TEST_ASSERT_TRUE(l.try_start(100 * kSec));
}

void test_limiter_first_request_at_nonzero_time_and_reset() {
  ScanLimiter l;
  TEST_ASSERT_TRUE(l.try_start(1));
  TEST_ASSERT_FALSE(l.try_start(2));
  l.reset();
  TEST_ASSERT_TRUE(l.try_start(3));
  TEST_ASSERT_EQUAL_UINT64(0, ScanLimiter().retry_after_us(0));
}

}  // namespace

void run_scan_tests() {
  RUN_TEST(test_sorted_by_rssi_descending);
  RUN_TEST(test_duplicates_collapse_keeping_strongest);
  RUN_TEST(test_duplicate_is_case_sensitive);
  RUN_TEST(test_equal_rssi_duplicate_prefers_secure_regardless_of_order);
  RUN_TEST(test_equal_rssi_orders_by_ssid);
  RUN_TEST(test_hidden_and_invalid_ssids_dropped);
  RUN_TEST(test_ssid_max_length_32_kept);
  RUN_TEST(test_utf8_sequences_cut_at_the_32_byte_buffer_end);
  RUN_TEST(test_limited_to_20_strongest);
  RUN_TEST(test_limit_boundaries_19_20_21);
  RUN_TEST(test_weak_duplicate_of_evicted_entry_does_not_resurrect);
  RUN_TEST(test_empty_and_null_input);
  RUN_TEST(test_huge_input_is_bounded);
  RUN_TEST(test_limiter_allows_one_per_five_seconds);
  RUN_TEST(test_limiter_first_request_at_nonzero_time_and_reset);
}
