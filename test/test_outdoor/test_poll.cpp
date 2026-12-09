#include <unity.h>

#include <initializer_list>
#include <limits>

#include "e4m/outdoor/poll.hpp"

using namespace e4m::outdoor;

namespace {

void test_a_success_waits_the_whole_interval() {
  for (uint32_t s : {60u, 600u, 3600u, 86400u}) {
    TEST_ASSERT_EQUAL_UINT32(s, poll_delay_s(s, 0));
  }
}

void test_failures_retry_sooner_and_back_off() {
  const uint32_t want[] = {30, 60, 120, 240, 480, 600, 600};
  for (uint32_t n = 1; n <= 7; ++n) {
    TEST_ASSERT_EQUAL_UINT32(want[n - 1], poll_delay_s(600, n));
  }
}

void test_a_short_interval_caps_the_retry() {
  TEST_ASSERT_EQUAL_UINT32(30, poll_delay_s(60, 1));
  TEST_ASSERT_EQUAL_UINT32(60, poll_delay_s(60, 2));
  TEST_ASSERT_EQUAL_UINT32(60, poll_delay_s(60, 3));
  TEST_ASSERT_EQUAL_UINT32(10, poll_delay_s(10, 1));
}

void test_a_long_failure_streak_neither_overflows_nor_exceeds() {
  for (uint32_t n : {27u, 28u, 29u, 32u, 33u, 1000u,
                     std::numeric_limits<uint32_t>::max()}) {
    TEST_ASSERT_EQUAL_UINT32(600, poll_delay_s(600, n));
    TEST_ASSERT_EQUAL_UINT32(86400, poll_delay_s(86400, n));
  }
}

void test_the_delay_never_shrinks_while_failing() {
  uint32_t prev = 0;
  for (uint32_t n = 1; n < 100; ++n) {
    const uint32_t d = poll_delay_s(86400, n);
    TEST_ASSERT_TRUE(d >= prev);
    TEST_ASSERT_TRUE(d <= 86400);
    prev = d;
  }
}

}  // namespace

void run_poll_tests() {
  RUN_TEST(test_a_success_waits_the_whole_interval);
  RUN_TEST(test_failures_retry_sooner_and_back_off);
  RUN_TEST(test_a_short_interval_caps_the_retry);
  RUN_TEST(test_a_long_failure_streak_neither_overflows_nor_exceeds);
  RUN_TEST(test_the_delay_never_shrinks_while_failing);
}
