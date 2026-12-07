#include <unity.h>

#include <cstdint>

#include "e4m/system/periodic.hpp"

using e4m::system::Periodic;

namespace {
constexpr uint64_t kSec = 1000;
constexpr uint64_t kDay = 86'400 * kSec;
}  // namespace

void test_periodic_first_then_every_period() {
  Periodic p(15 * kSec, 60 * kSec);
  TEST_ASSERT_FALSE(p.take(0));
  TEST_ASSERT_FALSE(p.take(15 * kSec - 1));
  TEST_ASSERT_TRUE(p.take(15 * kSec));
  TEST_ASSERT_FALSE(p.take(15 * kSec));  // once per period
  TEST_ASSERT_FALSE(p.take(75 * kSec - 1));
  TEST_ASSERT_TRUE(p.take(75 * kSec));
  TEST_ASSERT_TRUE(p.take(135 * kSec));
}

void test_periodic_wait_is_exact_and_capped() {
  Periodic p(15 * kSec, 60 * kSec);
  TEST_ASSERT_EQUAL_UINT32(15000, p.wait_ms(0, 100000));
  TEST_ASSERT_EQUAL_UINT32(1000, p.wait_ms(0, 1000));  // cap
  TEST_ASSERT_EQUAL_UINT32(1, p.wait_ms(15 * kSec - 1, 1000));
  // Overdue: the caller takes it right away, never a zero-length sleep.
  TEST_ASSERT_EQUAL_UINT32(1, p.wait_ms(15 * kSec, 1000));
  TEST_ASSERT_EQUAL_UINT32(1, p.wait_ms(99 * kSec, 1000));
}

// The old 32-bit code woke every 50 ms for good after 49.7 days of uptime.
void test_periodic_survives_the_32_bit_millisecond_wrap() {
  const uint64_t wrap = uint64_t(1) << 32;
  Periodic p(15 * kSec, 60 * kSec);
  unsigned fired = 0;
  for (uint64_t up = wrap - 5 * 60 * kSec; up < wrap + 5 * 60 * kSec;
       up += 50) {
    if (p.take(up)) ++fired;
  }
  TEST_ASSERT_EQUAL_UINT(10, fired);  // ten minutes, one a minute
}

void test_periodic_far_beyond_any_uptime() {
  const uint64_t bases[] = {(uint64_t(1) << 32) + 7, 400 * kDay,
                            (uint64_t(1) << 53), uint64_t(1) << 62};
  for (uint64_t base : bases) {
    Periodic p(15 * kSec, 60 * kSec);
    TEST_ASSERT_TRUE(p.take(base));  // first call after a long gap
    unsigned fired = 0;
    for (uint64_t up = base; up < base + 600 * kSec; up += 50) {
      if (p.take(up)) ++fired;
    }
    TEST_ASSERT_TRUE(fired >= 9 && fired <= 10);
  }
}

void test_periodic_stall_causes_one_report_not_a_burst() {
  Periodic p(15 * kSec, 60 * kSec);
  TEST_ASSERT_TRUE(p.take(15 * kSec));
  TEST_ASSERT_TRUE(p.take(10 * 60 * kSec));       // woke up 10 minutes late
  TEST_ASSERT_FALSE(p.take(10 * 60 * kSec));      // no catch-up burst
  TEST_ASSERT_FALSE(p.take(10 * 60 * kSec + 59 * kSec));
  TEST_ASSERT_TRUE(p.take(10 * 60 * kSec + 60 * kSec));
}

void test_periodic_as_a_rate_limiter() {
  Periodic p(0, 1000);  // at most one WARN per second
  unsigned shown = 0;
  for (uint64_t t = 0; t < 10 * kSec; t += 10) {
    if (p.take(t)) ++shown;
  }
  TEST_ASSERT_EQUAL_UINT(10, shown);
}

void test_periodic_zero_period_does_not_spin() {
  Periodic p(0, 0);
  TEST_ASSERT_TRUE(p.take(5));
  TEST_ASSERT_FALSE(p.take(5));  // period is raised to 1 ms
  TEST_ASSERT_TRUE(p.take(6));
}

void run_periodic_tests() {
  RUN_TEST(test_periodic_first_then_every_period);
  RUN_TEST(test_periodic_wait_is_exact_and_capped);
  RUN_TEST(test_periodic_survives_the_32_bit_millisecond_wrap);
  RUN_TEST(test_periodic_far_beyond_any_uptime);
  RUN_TEST(test_periodic_stall_causes_one_report_not_a_burst);
  RUN_TEST(test_periodic_as_a_rate_limiter);
  RUN_TEST(test_periodic_zero_period_does_not_spin);
}
