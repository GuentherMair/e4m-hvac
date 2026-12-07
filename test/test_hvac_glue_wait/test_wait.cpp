#include <unity.h>

#include <cstdint>
#include <cstdio>

#include "e4m/hvac/hvac.hpp"
#include "e4m/hvac/wait.hpp"

using e4m::hvac::kNever;
using e4m::hvac::ms_until;

void setUp() {}
void tearDown() {}

namespace {

struct Row {
  uint64_t due;
  uint64_t now;
  uint32_t cap;
  uint32_t want;
};

void run_rows(const Row* rows, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    char msg[64];
    snprintf(msg, sizeof msg, "row %zu", i);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(
        rows[i].want, ms_until(rows[i].due, rows[i].now, rows[i].cap), msg);
  }
}

}  // namespace

void test_due_or_overdue_is_zero() {
  const Row rows[] = {
      {0, 0, 1000, 0},            // "0 means now"
      {5000, 5000, 1000, 0},      // exactly due
      {4999, 5000, 1000, 0},      // overdue by 1 us
      {0, 123456789, 1000, 0},
      {1, UINT64_MAX, 1000, 0},
  };
  run_rows(rows, sizeof rows / sizeof rows[0]);
}

void test_rounds_up_so_the_wake_is_never_early() {
  const Row rows[] = {
      {5001, 5000, 1000, 1},      // 1 us left
      {5999, 5000, 1000, 1},
      {6000, 5000, 1000, 1},      // exactly 1 ms
      {6001, 5000, 1000, 2},      // 1 ms + 1 us
      {1000000 + 5000, 5000, 5000, 1000},
  };
  run_rows(rows, sizeof rows / sizeof rows[0]);
}

void test_cap_boundaries() {
  const Row rows[] = {
      {1000 * 100 - 1, 0, 100, 100},   // cap_us - 1 rounds up to the cap
      {1000 * 100, 0, 100, 100},       // exactly the cap
      {1000 * 100 + 1, 0, 100, 100},   // beyond
      {1000 * 99 + 1, 0, 100, 100},    // 99.001 ms rounds up to 100
      {1000 * 99, 0, 100, 99},
      {1000, 0, 0, 0},                 // cap 0 never sleeps
  };
  run_rows(rows, sizeof rows / sizeof rows[0]);
}

void test_never_and_huge_values_do_not_overflow() {
  const Row rows[] = {
      {kNever, 0, 60000, 60000},
      {kNever, 1, 60000, 60000},
      {kNever, kNever - 1, 60000, 1},   // 1 us left at the very top
      {UINT64_MAX - 500, 0, 4000000000u, 4000000000u},
      {kNever, 0, UINT32_MAX, UINT32_MAX},
  };
  run_rows(rows, sizeof rows / sizeof rows[0]);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_due_or_overdue_is_zero);
  RUN_TEST(test_rounds_up_so_the_wake_is_never_early);
  RUN_TEST(test_cap_boundaries);
  RUN_TEST(test_never_and_huge_values_do_not_overflow);
  return UNITY_END();
}
