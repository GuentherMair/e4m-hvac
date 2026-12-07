#include <unity.h>

#include <cstdint>
#include <cstdio>

#include "e4m/sensors/ports.hpp"
#include "e4m/sensors/state_policy.hpp"
#include "e4m/sensors/wait.hpp"

using e4m::sensors::ms_until;
using e4m::sensors::StateSavePolicy;

void setUp() {}
void tearDown() {}

namespace {

constexpr uint64_t kUs = 1000000;
constexpr uint64_t kH4 = 4ull * 3600 * kUs;

struct Row {
  uint64_t due;
  uint64_t now;
  uint32_t cap;
  uint32_t want;
};

void run_rows(const Row* rows, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    char msg[32];
    snprintf(msg, sizeof msg, "row %zu", i);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        rows[i].want, ms_until(rows[i].due, rows[i].now, rows[i].cap), msg);
  }
}

}  // namespace

void test_wait_due_overdue_round_up_and_cap() {
  const Row rows[] = {
      {0, 0, 1000, 0},
      {5000, 5000, 1000, 0},
      {4999, 5000, 1000, 0},
      {5001, 5000, 1000, 1},
      {6000, 5000, 1000, 1},
      {6001, 5000, 1000, 2},
      {1000 * 100 - 1, 0, 100, 100},
      {1000 * 100, 0, 100, 100},
      {1000 * 100 + 1, 0, 100, 100},
      {1000 * 99, 0, 100, 99},
      {1000, 0, 0, 0},
      {UINT64_MAX, 0, 60000, 60000},
      {UINT64_MAX, UINT64_MAX - 1, 60000, 1},
      {UINT64_MAX - 500, 0, UINT32_MAX, UINT32_MAX},
  };
  run_rows(rows, sizeof rows / sizeof rows[0]);
}

void test_policy_period_boundaries() {
  StateSavePolicy p;
  p.reset(10 * kUs);
  TEST_ASSERT_FALSE(p.due(10 * kUs, 3));
  TEST_ASSERT_FALSE(p.due(10 * kUs + kH4 - 1, 3));
  TEST_ASSERT_TRUE(p.due(10 * kUs + kH4, 3));
  TEST_ASSERT_TRUE(p.due(10 * kUs + kH4 + 1, 3));
  TEST_ASSERT_EQUAL_UINT64(10 * kUs + kH4, p.next_due_us());
}

void test_policy_saved_restarts_the_period() {
  StateSavePolicy p;
  p.reset(0);
  p.saved(kH4 + 5 * kUs);
  TEST_ASSERT_FALSE(p.due(2 * kH4, 3));
  TEST_ASSERT_TRUE(p.due(2 * kH4 + 5 * kUs, 3));
}

void test_policy_accuracy_gate() {
  StateSavePolicy p;
  p.reset(0);
  const uint64_t late = kH4 * 10;
  // 0 = still stabilising, 0xFF = no IAQ output yet, > 3 = garbage.
  TEST_ASSERT_FALSE(p.due(late, 0));
  TEST_ASSERT_FALSE(p.due(late, 0xFF));
  TEST_ASSERT_FALSE(p.due(late, 4));
  TEST_ASSERT_TRUE(p.due(late, 1));
  TEST_ASSERT_TRUE(p.due(late, 2));
  TEST_ASSERT_TRUE(p.due(late, 3));
  TEST_ASSERT_FALSE(p.allowed(0));
  TEST_ASSERT_FALSE(p.allowed(0xFF));
  TEST_ASSERT_TRUE(p.allowed(1));
  TEST_ASSERT_TRUE(p.allowed(3));
  TEST_ASSERT_FALSE(p.allowed(4));
}

void test_policy_clock_going_backwards_is_not_due() {
  StateSavePolicy p;
  p.reset(100 * kUs);
  TEST_ASSERT_FALSE(p.due(50 * kUs, 3));
}

void test_policy_custom_period() {
  StateSavePolicy p(1000);
  p.reset(0);
  TEST_ASSERT_FALSE(p.due(999, 2));
  TEST_ASSERT_TRUE(p.due(1000, 2));
}

void test_state_is_saved_for_every_planned_reboot_but_a_factory_reset() {
  using e4m::RebootReason;
  const RebootReason saved[] = {RebootReason::User, RebootReason::Config,
                                RebootReason::Ota, RebootReason::Watchdog,
                                RebootReason::Mqtt};
  for (RebootReason r : saved) {
    TEST_ASSERT_TRUE(e4m::sensors::save_before_reboot(r));
  }
  // The reset erases the state a moment later: do not race the erase.
  TEST_ASSERT_FALSE(
      e4m::sensors::save_before_reboot(RebootReason::FactoryReset));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_state_is_saved_for_every_planned_reboot_but_a_factory_reset);
  RUN_TEST(test_wait_due_overdue_round_up_and_cap);
  RUN_TEST(test_policy_period_boundaries);
  RUN_TEST(test_policy_saved_restarts_the_period);
  RUN_TEST(test_policy_accuracy_gate);
  RUN_TEST(test_policy_clock_going_backwards_is_not_due);
  RUN_TEST(test_policy_custom_period);
  return UNITY_END();
}
