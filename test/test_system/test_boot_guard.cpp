#include <unity.h>

#include <cstdint>
#include <cstring>

#include "e4m/system/boot_guard.hpp"

using e4m::system::BootMode;
using e4m::system::BootRecord;
using e4m::system::BootSupervisor;

namespace {

constexpr uint64_t kSec = 1'000'000;
constexpr uint32_t kBuild = 0xA1B2C3D4;

// One power-up of the firmware: decide, optionally prove stable.
struct Boot {
  BootMode mode;
  uint32_t failures_before;
};

Boot boot(BootRecord& rec, uint32_t build = kBuild) {
  BootSupervisor sv(rec, build);
  return {sv.mode(), sv.failures_before()};
}

// Boot, reach BootDone at `done_us`, and survive the stability window.
Boot boot_and_stabilise(BootRecord& rec, uint64_t done_us = 10 * kSec,
                        uint32_t build = kBuild) {
  BootSupervisor sv(rec, build);
  sv.boot_done(done_us);
  const bool early = sv.poll_stable(done_us + BootSupervisor::kStableUs - 1);
  TEST_ASSERT_FALSE(early);
  sv.poll_stable(done_us + BootSupervisor::kStableUs);
  return {sv.mode(), sv.failures_before()};
}

int mode_int(BootMode m) { return static_cast<int>(m); }

}  // namespace

void test_garbage_memory_starts_a_normal_boot() {
  const uint8_t patterns[] = {0x00, 0xFF, 0xA5, 0x5A, 0x01, 0x80};
  for (uint8_t p : patterns) {
    BootRecord rec;
    std::memset(&rec, p, sizeof rec);
    const Boot b = boot(rec);
    TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(b.mode));
    TEST_ASSERT_EQUAL_UINT32(0, b.failures_before);
  }
}

void test_three_unproven_boots_lead_to_safe_mode() {
  BootRecord rec{};
  for (int i = 0; i < 3; ++i) {
    const Boot b = boot(rec);  // crashes before it proves itself
    TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(b.mode));
    TEST_ASSERT_EQUAL_UINT32(static_cast<uint32_t>(i), b.failures_before);
  }
  const Boot fourth = boot(rec);
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Safe), mode_int(fourth.mode));
  TEST_ASSERT_EQUAL_UINT32(3, fourth.failures_before);
}

void test_two_failures_then_a_stable_boot_never_reach_safe_mode() {
  BootRecord rec{};
  boot(rec);
  boot(rec);
  const Boot ok = boot_and_stabilise(rec);
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(ok.mode));
  for (int i = 0; i < 10; ++i) {  // the counter really restarted
    const Boot b = boot_and_stabilise(rec);
    TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(b.mode));
    TEST_ASSERT_EQUAL_UINT32(0, b.failures_before);
  }
}

void test_a_boot_that_dies_inside_the_window_still_counts() {
  BootRecord rec{};
  for (int i = 0; i < 3; ++i) {
    BootSupervisor sv(rec, kBuild);
    sv.boot_done(5 * kSec);
    // 29 s later it crashes: never stable.
    TEST_ASSERT_FALSE(sv.poll_stable(5 * kSec + 29 * kSec));
  }
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Safe), mode_int(boot(rec).mode));
}

void test_stability_needs_boot_done() {
  BootRecord rec{};
  BootSupervisor sv(rec, kBuild);
  TEST_ASSERT_FALSE(sv.poll_stable(1000 * kSec));  // BootDone never reached
  sv.boot_done(1000 * kSec);
  TEST_ASSERT_TRUE(sv.poll_stable(1000 * kSec + BootSupervisor::kStableUs));
  // Reported exactly once.
  TEST_ASSERT_FALSE(sv.poll_stable(2000 * kSec));
}

void test_safe_mode_is_sticky_until_something_changes() {
  BootRecord rec{};
  for (int i = 0; i < 3; ++i) boot(rec);
  for (int i = 0; i < 5; ++i) {
    // Even a safe boot that stays up must not flip the next boot to Normal:
    // the broken image would crash again.
    const Boot b = boot_and_stabilise(rec);
    TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Safe), mode_int(b.mode));
  }
  // The counter does not run away either.
  TEST_ASSERT_TRUE(rec.failures <= BootSupervisor::kSafeAfterFailures);
}

void test_a_new_image_leaves_safe_mode() {
  BootRecord rec{};
  for (int i = 0; i < 4; ++i) boot(rec);
  const Boot b = boot(rec, kBuild + 1);  // OTA delivered another build
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(b.mode));
  TEST_ASSERT_EQUAL_UINT32(0, b.failures_before);
}

void test_a_planned_restart_is_not_a_failure() {
  BootRecord rec{};
  boot(rec);
  boot(rec);
  {
    BootSupervisor sv(rec, kBuild);  // failures_before == 2, now 3 unproven
    sv.planned_restart();            // user pressed reboot / OTA finished
  }
  const Boot b = boot(rec);
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(b.mode));
  TEST_ASSERT_EQUAL_UINT32(0, b.failures_before);
}

void test_a_planned_restart_leaves_safe_mode() {
  // The factory reset path: the user's way out of a broken configuration.
  BootRecord rec{};
  for (int i = 0; i < 4; ++i) boot(rec);
  {
    BootSupervisor sv(rec, kBuild);
    TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Safe), mode_int(sv.mode()));
    sv.planned_restart();
  }
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(boot(rec).mode));
}

void test_a_damaged_record_is_not_trusted() {
  BootRecord rec{};
  for (int i = 0; i < 4; ++i) boot(rec);  // safe mode reached
  rec.failures ^= 0x8;                    // one flipped bit in RTC memory
  const Boot b = boot(rec);
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(b.mode));
  TEST_ASSERT_EQUAL_UINT32(0, b.failures_before);

  BootRecord huge{};
  boot(huge);
  huge.failures = 0xFFFFFFFFu;  // checksum no longer matches
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Normal), mode_int(boot(huge).mode));
}

void test_the_counter_saturates() {
  BootRecord rec{};
  for (int i = 0; i < 1000; ++i) boot(rec);
  TEST_ASSERT_TRUE(rec.failures <= BootSupervisor::kSafeAfterFailures);
  TEST_ASSERT_EQUAL_INT(mode_int(BootMode::Safe), mode_int(boot(rec).mode));
}

void test_the_stability_window_is_exact_near_the_clock_limits() {
  const uint64_t starts[] = {0, 4294967296000ull * 1000 - 5 * kSec,
                             (1ull << 63) - 5 * kSec};
  for (uint64_t done : starts) {
    BootRecord rec{};
    BootSupervisor sv(rec, kBuild);
    sv.boot_done(done);
    TEST_ASSERT_FALSE(sv.poll_stable(done + BootSupervisor::kStableUs - 1));
    TEST_ASSERT_TRUE(sv.poll_stable(done + BootSupervisor::kStableUs));
  }
}

void test_a_clock_that_looks_backwards_never_confirms_early() {
  BootRecord rec{};
  BootSupervisor sv(rec, kBuild);
  sv.boot_done(100 * kSec);
  TEST_ASSERT_FALSE(sv.poll_stable(50 * kSec));
  TEST_ASSERT_FALSE(sv.poll_stable(0));
}

void run_boot_guard_tests() {
  RUN_TEST(test_garbage_memory_starts_a_normal_boot);
  RUN_TEST(test_three_unproven_boots_lead_to_safe_mode);
  RUN_TEST(test_two_failures_then_a_stable_boot_never_reach_safe_mode);
  RUN_TEST(test_a_boot_that_dies_inside_the_window_still_counts);
  RUN_TEST(test_stability_needs_boot_done);
  RUN_TEST(test_safe_mode_is_sticky_until_something_changes);
  RUN_TEST(test_a_new_image_leaves_safe_mode);
  RUN_TEST(test_a_planned_restart_is_not_a_failure);
  RUN_TEST(test_a_planned_restart_leaves_safe_mode);
  RUN_TEST(test_a_damaged_record_is_not_trusted);
  RUN_TEST(test_the_counter_saturates);
  RUN_TEST(test_the_stability_window_is_exact_near_the_clock_limits);
  RUN_TEST(test_a_clock_that_looks_backwards_never_confirms_early);
}
