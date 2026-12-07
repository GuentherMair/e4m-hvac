#include <unity.h>

#include <cstdint>

#include "e4m/net/backoff.hpp"
#include "e4m/types.hpp"
#include "net_fake_random.hpp"
#include "suites.hpp"

using namespace e4m::net;
using e4m::fakes::NetScriptedRandom;
using e4m::fakes::NetXorShift;

namespace {

constexpr uint64_t kSec = 1000000ull;

// r % 401 == 200 means jitter factor exactly 1.0.
constexpr uint32_t kNoJitter = 200;

void test_base_sequence_1_2_4_8_16_30_then_steady() {
  const uint64_t expected_s[] = {1, 2, 4, 8, 16, 30, 30, 30, 30};
  for (uint32_t i = 0; i < 9; ++i)
    TEST_ASSERT_EQUAL_UINT64(expected_s[i] * kSec, Backoff::base_delay_us(i + 1));
  TEST_ASSERT_EQUAL_UINT64(30 * kSec, Backoff::base_delay_us(1000000));
  TEST_ASSERT_EQUAL_UINT64(30 * kSec, Backoff::base_delay_us(UINT32_MAX));
}

void test_failure_zero_means_no_delay() {
  TEST_ASSERT_EQUAL_UINT64(0, Backoff::base_delay_us(0));
}

void test_jitter_bounds_and_extremes() {
  const uint64_t base = 10 * kSec;
  // r % 401 == 0 -> -20 %, == 400 -> +20 %, == 200 -> exact.
  TEST_ASSERT_EQUAL_UINT64(8 * kSec, Backoff::jittered(base, 0));
  TEST_ASSERT_EQUAL_UINT64(12 * kSec, Backoff::jittered(base, 400));
  TEST_ASSERT_EQUAL_UINT64(10 * kSec, Backoff::jittered(base, 200));
  TEST_ASSERT_EQUAL_UINT64(8 * kSec, Backoff::jittered(base, 401));
  for (uint32_t r : {0u, 1u, 199u, 200u, 399u, 400u, 401u, 0xFFFFFFFFu,
                     0x80000000u, 123456789u}) {
    const uint64_t d = Backoff::jittered(base, r);
    TEST_ASSERT_TRUE(d >= 8 * kSec);
    TEST_ASSERT_TRUE(d <= 12 * kSec);
  }
  TEST_ASSERT_EQUAL_UINT64(0, Backoff::jittered(0, 12345));
}

void test_sequence_without_jitter_then_reset() {
  NetScriptedRandom rng(kNoJitter);
  Backoff b(rng);
  const uint64_t expected_s[] = {1, 2, 4, 8, 16, 30, 30, 30};
  for (uint64_t s : expected_s) TEST_ASSERT_EQUAL_UINT64(s * kSec, b.next_delay_us());
  TEST_ASSERT_EQUAL_UINT32(8, b.failures());
  b.reset();
  TEST_ASSERT_EQUAL_UINT32(0, b.failures());
  TEST_ASSERT_EQUAL_UINT64(1 * kSec, b.next_delay_us());
  TEST_ASSERT_EQUAL_UINT64(2 * kSec, b.next_delay_us());
}

void test_random_jitter_always_within_20_percent() {
  NetXorShift rng(12345);
  Backoff b(rng);
  uint64_t min_seen_ratio = UINT64_MAX, max_seen_ratio = 0;
  for (int round = 0; round < 200; ++round) {
    b.reset();
    for (uint32_t i = 1; i <= 12; ++i) {
      const uint64_t base = Backoff::base_delay_us(i);
      const uint64_t d = b.next_delay_us();
      TEST_ASSERT_TRUE(d >= base * 8 / 10);
      TEST_ASSERT_TRUE(d <= base * 12 / 10);
      const uint64_t permille = d * 1000 / base;
      if (permille < min_seen_ratio) min_seen_ratio = permille;
      if (permille > max_seen_ratio) max_seen_ratio = permille;
    }
  }
  // The generator really spreads over the band (not stuck at one value).
  TEST_ASSERT_TRUE(min_seen_ratio < 830);
  TEST_ASSERT_TRUE(max_seen_ratio > 1170);
}

void test_failure_counter_saturates() {
  NetScriptedRandom rng(kNoJitter);
  Backoff b(rng);
  for (int i = 0; i < 100000; ++i) b.next_delay_us();
  TEST_ASSERT_EQUAL_UINT64(30 * kSec, b.next_delay_us());
  TEST_ASSERT_TRUE(b.failures() >= 100000);
}

}  // namespace

void run_backoff_tests() {
  RUN_TEST(test_base_sequence_1_2_4_8_16_30_then_steady);
  RUN_TEST(test_failure_zero_means_no_delay);
  RUN_TEST(test_jitter_bounds_and_extremes);
  RUN_TEST(test_sequence_without_jitter_then_reset);
  RUN_TEST(test_random_jitter_always_within_20_percent);
  RUN_TEST(test_failure_counter_saturates);
}
