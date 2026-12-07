#include <unity.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "e4m/logbus/bus.hpp"
#include "e4m/logbus/ring.hpp"

using e4m::logbus::Entry;
using e4m::logbus::kDefaultLogBytes;
using e4m::logbus::Level;
using e4m::logbus::LogRing;

namespace {

struct Collected {
  std::vector<uint32_t> seqs;
  std::vector<uint64_t> times;
  std::vector<std::string> texts;
  std::vector<Level> levels;
};

template <std::size_t N>
Collected collect(const LogRing<N>& ring, uint32_t since) {
  Collected c;
  ring.snapshot(since, [&c](const Entry& e) {
    c.seqs.push_back(e.seq);
    c.times.push_back(e.t_us);
    c.texts.emplace_back(e.text);
    c.levels.push_back(e.level);
  });
  return c;
}

void expect_seqs(const std::vector<uint32_t>& got,
                 const std::vector<uint32_t>& want) {
  TEST_ASSERT_EQUAL_UINT(want.size(), got.size());
  for (std::size_t i = 0; i < want.size(); ++i) {
    TEST_ASSERT_EQUAL_UINT32(want[i], got[i]);
  }
}

}  // namespace

void test_empty_ring() {
  LogRing<256> ring;
  TEST_ASSERT_EQUAL_UINT32(1, ring.oldest_seq());
  TEST_ASSERT_EQUAL_UINT32(0, ring.newest_seq());
  TEST_ASSERT_EQUAL_UINT32(0, ring.dropped_count());
  TEST_ASSERT_EQUAL_UINT(0, collect(ring, 0).seqs.size());
}

void test_push_and_snapshot_order_and_fields() {
  LogRing<256> ring;
  TEST_ASSERT_EQUAL_UINT32(1, ring.push(Level::Info, "one", 100));
  TEST_ASSERT_EQUAL_UINT32(2, ring.push(Level::Warn, "two", 200));
  TEST_ASSERT_EQUAL_UINT32(3, ring.push(Level::Error, "three", 300));

  const Collected c = collect(ring, 0);
  expect_seqs(c.seqs, {1, 2, 3});
  TEST_ASSERT_EQUAL_UINT64(100, c.times[0]);
  TEST_ASSERT_EQUAL_UINT64(300, c.times[2]);
  TEST_ASSERT_EQUAL_STRING("two", c.texts[1].c_str());
  TEST_ASSERT_TRUE(c.levels[0] == Level::Info);
  TEST_ASSERT_TRUE(c.levels[1] == Level::Warn);
  TEST_ASSERT_TRUE(c.levels[2] == Level::Error);
  TEST_ASSERT_EQUAL_UINT32(1, ring.oldest_seq());
  TEST_ASSERT_EQUAL_UINT32(3, ring.newest_seq());
}

void test_snapshot_since_values() {
  LogRing<256> ring;
  for (int i = 0; i < 5; ++i) ring.push(Level::Info, "x", 0);

  struct Case {
    uint32_t since;
    std::vector<uint32_t> want;
  };
  const Case cases[] = {
      {0, {1, 2, 3, 4, 5}}, {1, {2, 3, 4, 5}}, {3, {4, 5}},
      {4, {5}},             {5, {}},           {99, {}},
  };
  for (const Case& k : cases) {
    expect_seqs(collect(ring, k.since).seqs, k.want);
  }
}

void test_seq_wraps_past_u32_max() {
  LogRing<256> ring(0xFFFFFFFEu);
  TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFEu, ring.push(Level::Info, "a", 0));
  TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFu, ring.push(Level::Info, "b", 0));
  TEST_ASSERT_EQUAL_UINT32(0u, ring.push(Level::Info, "c", 0));
  TEST_ASSERT_EQUAL_UINT32(1u, ring.push(Level::Info, "d", 0));
  TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFEu, ring.oldest_seq());
  TEST_ASSERT_EQUAL_UINT32(1u, ring.newest_seq());

  expect_seqs(collect(ring, 0xFFFFFFFDu).seqs, {0xFFFFFFFEu, 0xFFFFFFFFu, 0u, 1u});
  expect_seqs(collect(ring, 0xFFFFFFFEu).seqs, {0xFFFFFFFFu, 0u, 1u});
  expect_seqs(collect(ring, 0xFFFFFFFFu).seqs, {0u, 1u});
  expect_seqs(collect(ring, 0u).seqs, {1u});
  expect_seqs(collect(ring, 1u).seqs, {});
}

void test_evicts_as_many_as_needed() {
  // Each record costs 14 header bytes plus its text. Capacity 180 holds one
  // 160-char line (174 bytes), the smallest legal size.
  LogRing<180> ring;
  ring.push(Level::Info, "", 1);                     // seq 1, 14 bytes
  ring.push(Level::Info, "", 2);                     // seq 2, 14 bytes
  ring.push(Level::Info, "", 3);                     // seq 3, 14 bytes
  ring.push(Level::Info, std::string(100, 'm'), 4);  // seq 4, 114 bytes
  TEST_ASSERT_EQUAL_UINT32(0, ring.dropped_count());

  // 54 bytes needed, 24 free: three 14-byte evictions are required.
  ring.push(Level::Info, std::string(40, 'z'), 5);
  expect_seqs(collect(ring, 0).seqs, {4, 5});
  TEST_ASSERT_EQUAL_UINT32(3, ring.dropped_count());
  TEST_ASSERT_EQUAL_UINT32(4, ring.oldest_seq());
}

void test_evicts_only_what_fits() {
  LogRing<180> ring;
  ring.push(Level::Info, "", 0);                    // seq 1, 14 bytes
  ring.push(Level::Info, std::string(100, 'a'), 0);  // seq 2, 114 bytes
  ring.push(Level::Info, std::string(36, 'b'), 0);   // seq 3, 50 bytes
  TEST_ASSERT_EQUAL_UINT32(0, ring.dropped_count());
  // 14 bytes needed, 2 free: evicting seq 1 alone is enough.
  ring.push(Level::Info, "", 0);                    // seq 4
  expect_seqs(collect(ring, 0).seqs, {2, 3, 4});
  TEST_ASSERT_EQUAL_UINT32(1, ring.dropped_count());
}

void test_buffer_wrap_keeps_text_intact() {
  // 17-byte records: ten fit in 180 bytes, so the buffer wraps repeatedly.
  LogRing<180> ring;
  char text[8];
  for (int i = 1; i <= 30; ++i) {
    std::snprintf(text, sizeof text, "e%02d", i);
    ring.push(Level::Debug, text, static_cast<uint64_t>(i) * 10);
  }
  const Collected c = collect(ring, 0);
  expect_seqs(c.seqs, {21, 22, 23, 24, 25, 26, 27, 28, 29, 30});
  TEST_ASSERT_EQUAL_STRING("e21", c.texts[0].c_str());
  TEST_ASSERT_EQUAL_STRING("e30", c.texts[9].c_str());
  TEST_ASSERT_EQUAL_UINT64(300, c.times[9]);
  TEST_ASSERT_EQUAL_UINT32(20, ring.dropped_count());
}

void test_default_capacity_is_8_kib() {
  TEST_ASSERT_EQUAL_UINT(8192, kDefaultLogBytes);
  // 160-char lines cost 174 bytes: 8192 / 174 = 47 retained.
  LogRing<> ring;
  const std::string line(160, 'q');
  for (int i = 0; i < 100; ++i) ring.push(Level::Info, line, 0);
  TEST_ASSERT_EQUAL_UINT(47, collect(ring, 0).seqs.size());
  TEST_ASSERT_EQUAL_UINT32(53, ring.dropped_count());
}

void test_truncation_boundary() {
  const std::size_t sizes[] = {159, 160, 161};
  for (std::size_t n : sizes) {
    LogRing<1024> ring;
    ring.push(Level::Info, std::string(n, 'a'), 0);
    const std::string want =
        n <= 160 ? std::string(n, 'a') : std::string(157, 'a') + "...";
    const Collected c = collect(ring, 0);
    TEST_ASSERT_EQUAL_UINT(1, c.texts.size());
    TEST_ASSERT_EQUAL_UINT(want.size(), c.texts[0].size());
    TEST_ASSERT_EQUAL_STRING(want.c_str(), c.texts[0].c_str());
  }
}

void test_very_long_line_is_bounded() {
  LogRing<256> ring;
  ring.push(Level::Info, std::string(100000, 'x'), 0);
  const Collected c = collect(ring, 0);
  TEST_ASSERT_EQUAL_UINT(160, c.texts[0].size());
}

void test_push_redacts_secret_values() {
  LogRing<256> ring;
  ring.push(Level::Info, "wifi_psk=abc123", 0);
  TEST_ASSERT_EQUAL_STRING("wifi_psk=******", collect(ring, 0).texts[0].c_str());
}

void test_clear_keeps_seq_monotonic() {
  LogRing<180> ring;
  for (int i = 0; i < 5; ++i) ring.push(Level::Info, std::string(100, 'c'), 0);
  TEST_ASSERT_EQUAL_UINT32(4, ring.dropped_count());
  ring.clear();
  TEST_ASSERT_EQUAL_UINT(0, collect(ring, 0).seqs.size());
  TEST_ASSERT_EQUAL_UINT32(0, ring.dropped_count());
  TEST_ASSERT_EQUAL_UINT32(6, ring.oldest_seq());
  TEST_ASSERT_EQUAL_UINT32(6, ring.push(Level::Info, "after", 0));
  expect_seqs(collect(ring, 0).seqs, {6});
}

void run_ring_tests() {
  RUN_TEST(test_empty_ring);
  RUN_TEST(test_push_and_snapshot_order_and_fields);
  RUN_TEST(test_snapshot_since_values);
  RUN_TEST(test_seq_wraps_past_u32_max);
  RUN_TEST(test_evicts_as_many_as_needed);
  RUN_TEST(test_evicts_only_what_fits);
  RUN_TEST(test_buffer_wrap_keeps_text_intact);
  RUN_TEST(test_default_capacity_is_8_kib);
  RUN_TEST(test_truncation_boundary);
  RUN_TEST(test_very_long_line_is_bounded);
  RUN_TEST(test_push_redacts_secret_values);
  RUN_TEST(test_clear_keeps_seq_monotonic);
}
