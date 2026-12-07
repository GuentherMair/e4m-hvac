#include <unity.h>

#include <cstdint>
#include <optional>

#include "e4m/ui_button/button.hpp"
#include "e4m/ui_button/timing.hpp"

using e4m::ui_button::Button;
using e4m::ui_button::Fired;

namespace {

constexpr uint64_t kMs = 1000;
constexpr uint64_t kSec = 1000 * kMs;
constexpr uint64_t kDebounce = 30 * kMs;

// Feeds samples and ticks, and records when each event first fires.
struct Recorder {
  Button button;
  int setups = 0;
  int resets = 0;
  uint64_t setup_at = 0;
  uint64_t reset_at = 0;

  void feed(bool pressed, uint64_t now) {
    note(button.feed(pressed, now), now);
  }
  void tick(uint64_t now) { note(button.tick(now), now); }

  void note(Fired f, uint64_t now) {
    if (f.setup) {
      ++setups;
      setup_at = now;
    }
    if (f.reset) {
      ++resets;
      reset_at = now;
    }
  }
};

}  // namespace

void setUp() {}
void tearDown() {}

void test_timing_constants() {
  using namespace e4m::ui_button::timing;
  TEST_ASSERT_EQUAL_UINT64(30 * kMs, kDebounceUs);
  TEST_ASSERT_EQUAL_UINT64(50 * kMs, kMinPressUs);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, kSetupHoldUs);
  TEST_ASSERT_EQUAL_UINT64(10 * kSec, kResetHoldUs);
}

void test_setup_fires_at_exactly_3_0_s() {
  Recorder r;
  r.feed(true, 0);
  r.tick(kDebounce);
  r.tick(3 * kSec - 1);
  TEST_ASSERT_EQUAL(0, r.setups);
  r.tick(3 * kSec);
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, r.setup_at);
  r.tick(3 * kSec);
  TEST_ASSERT_EQUAL(1, r.setups);
}

void test_reset_fires_at_exactly_10_0_s() {
  Recorder r;
  r.feed(true, 0);
  r.tick(kDebounce);
  r.tick(10 * kSec - 1);
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL(0, r.resets);
  r.tick(10 * kSec);
  TEST_ASSERT_EQUAL(1, r.resets);
  TEST_ASSERT_EQUAL_UINT64(10 * kSec, r.reset_at);
  TEST_ASSERT_EQUAL(1, r.setups);
}

void test_holds_measured_from_first_pressed_sample() {
  Recorder r;
  r.feed(true, 1234);
  r.tick(1234 + kDebounce);
  r.tick(1234 + 3 * kSec - 1);
  TEST_ASSERT_EQUAL(0, r.setups);
  r.tick(1234 + 3 * kSec);
  TEST_ASSERT_EQUAL(1, r.setups);
}

void test_debounce_accepts_press_at_30_ms() {
  Button b;
  b.feed(true, 0);
  TEST_ASSERT_EQUAL_UINT64(kDebounce, *b.next_due_us());
  b.feed(true, kDebounce - 1);
  TEST_ASSERT_EQUAL_UINT64(kDebounce, *b.next_due_us());
  b.feed(true, kDebounce);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, *b.next_due_us());
}

void test_short_presses_never_fire() {
  const uint64_t lengths[] = {0, 1 * kMs, 29 * kMs, 49 * kMs, 50 * kMs,
                              2999 * kMs};
  for (uint64_t len : lengths) {
    Recorder r;
    r.feed(true, 0);
    r.tick(kDebounce);
    r.feed(false, len);
    r.tick(len + kDebounce);
    r.tick(12 * kSec);
    TEST_ASSERT_EQUAL(0, r.setups);
    TEST_ASSERT_EQUAL(0, r.resets);
  }
}

void test_release_bounce_during_hold_is_ignored() {
  Recorder r;
  r.feed(true, 0);
  r.tick(kDebounce);
  r.feed(false, 2 * kSec);
  r.feed(true, 2 * kSec + 10 * kMs);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, *r.button.next_due_us());
  r.tick(3 * kSec);
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, r.setup_at);
}

void test_glitches_do_not_break_hold() {
  Recorder r;
  r.feed(true, 0);
  for (uint64_t t = 1; t <= 10 * kSec / kMs; ++t) {
    const bool glitch_1ms = t == 1000;
    const bool glitch_29ms = t >= 1500 && t <= 1528;
    r.feed(!(glitch_1ms || glitch_29ms), t * kMs);
  }
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, r.setup_at);
  TEST_ASSERT_EQUAL(1, r.resets);
  TEST_ASSERT_EQUAL_UINT64(10 * kSec, r.reset_at);
}

// Release sample at `release_ms` (press starts at 0, 1 ms sample grid).
struct PhaseCase {
  uint64_t release_ms;
  bool setup;
  bool reset;
};

void test_release_at_each_phase() {
  const PhaseCase cases[] = {
      {10, false, false},     {29, false, false},   {2999, false, false},
      {3000, false, false},   {3001, true, false},  {5000, true, false},
      {9999, true, false},    {10000, true, false}, {10001, true, true},
  };
  for (const PhaseCase& c : cases) {
    Recorder r;
    for (uint64_t t = 0; t <= 12000; ++t) {
      const uint64_t now = t * kMs;
      if (t < c.release_ms) {
        r.feed(true, now);
      } else if (t == c.release_ms) {
        r.feed(false, now);
      } else {
        r.tick(now);
      }
    }
    TEST_ASSERT_EQUAL(c.setup ? 1 : 0, r.setups);
    TEST_ASSERT_EQUAL(c.reset ? 1 : 0, r.resets);
  }
}

void test_release_exactly_at_boundaries_is_not_a_hold() {
  Recorder r;
  r.feed(true, 0);
  r.tick(kDebounce);
  r.feed(false, 3 * kSec);
  r.tick(3 * kSec + kDebounce);
  r.tick(12 * kSec);
  TEST_ASSERT_EQUAL(0, r.setups);
  TEST_ASSERT_EQUAL(0, r.resets);
}

void test_press_one_us_before_release_boundary_counts() {
  Recorder r;
  r.feed(true, 0);
  r.tick(kDebounce);
  r.feed(false, 3 * kSec + 1);
  r.tick(3 * kSec + 1 + kDebounce);
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec + 1, r.setup_at);
}

void test_no_event_after_release() {
  Recorder r;
  r.feed(true, 0);
  r.tick(kDebounce);
  r.tick(3 * kSec);
  r.feed(false, 4 * kSec);
  for (uint64_t t = 4 * kSec; t <= 60 * kSec; t += kSec) {
    r.tick(t);
  }
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL(0, r.resets);
  TEST_ASSERT_FALSE(r.button.next_due_us().has_value());
}

void test_double_press_fires_once_per_press() {
  Recorder r;
  r.feed(true, 0);
  r.tick(kDebounce);
  r.feed(false, 1 * kSec);
  r.tick(2 * kSec);
  r.feed(true, 2 * kSec);
  r.tick(2 * kSec + kDebounce);
  r.tick(5 * kSec);
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL_UINT64(5 * kSec, r.setup_at);
  r.feed(false, 6 * kSec);
  r.tick(6 * kSec + kDebounce);
  r.feed(true, 7 * kSec);
  r.tick(7 * kSec + kDebounce);
  r.tick(10 * kSec);
  TEST_ASSERT_EQUAL(2, r.setups);
  TEST_ASSERT_EQUAL_UINT64(10 * kSec, r.setup_at);
  r.tick(17 * kSec);
  TEST_ASSERT_EQUAL(1, r.resets);
  TEST_ASSERT_EQUAL_UINT64(17 * kSec, r.reset_at);
}

void test_very_long_hold_fires_each_event_once() {
  Recorder r;
  r.feed(true, 0);
  r.tick(kDebounce);
  for (uint64_t t = kSec; t <= 1000 * kSec; t += kSec) {
    r.tick(t);
  }
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL(1, r.resets);
  TEST_ASSERT_FALSE(r.button.next_due_us().has_value());
}

void test_next_due_tracks_thresholds() {
  Button b;
  TEST_ASSERT_FALSE(b.next_due_us().has_value());
  b.feed(true, 0);
  TEST_ASSERT_EQUAL_UINT64(kDebounce, *b.next_due_us());
  b.tick(kDebounce);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, *b.next_due_us());
  b.tick(3 * kSec);
  TEST_ASSERT_EQUAL_UINT64(10 * kSec, *b.next_due_us());
  b.tick(10 * kSec);
  TEST_ASSERT_FALSE(b.next_due_us().has_value());
}

void test_next_due_when_release_blocks_threshold() {
  Button b;
  b.feed(true, 0);
  b.tick(kDebounce);
  b.feed(false, 3 * kSec);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec + kDebounce, *b.next_due_us());
}

// Holds that start near the 64-bit wrap must behave like any other.
void check_hold_from(uint64_t base) {
  Recorder r;
  r.feed(true, base);
  r.tick(base + kDebounce);
  r.tick(base + 3 * kSec - 1);
  TEST_ASSERT_EQUAL(0, r.setups);
  r.tick(base + 3 * kSec);
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL_UINT64(base + 3 * kSec, r.setup_at);
  r.tick(base + 10 * kSec - 1);
  TEST_ASSERT_EQUAL(0, r.resets);
  r.tick(base + 10 * kSec);
  TEST_ASSERT_EQUAL(1, r.resets);
  r.feed(false, base + 11 * kSec);
  r.tick(base + 20 * kSec);
  TEST_ASSERT_EQUAL(1, r.setups);
  TEST_ASSERT_EQUAL(1, r.resets);
}

void test_wrap_safety_near_half_range() {
  check_hold_from(UINT64_MAX / 2 - kSec);
}

void test_wrap_safety_across_64_bit_overflow() {
  check_hold_from(UINT64_MAX - 2 * kSec);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_timing_constants);
  RUN_TEST(test_setup_fires_at_exactly_3_0_s);
  RUN_TEST(test_reset_fires_at_exactly_10_0_s);
  RUN_TEST(test_holds_measured_from_first_pressed_sample);
  RUN_TEST(test_debounce_accepts_press_at_30_ms);
  RUN_TEST(test_short_presses_never_fire);
  RUN_TEST(test_release_bounce_during_hold_is_ignored);
  RUN_TEST(test_glitches_do_not_break_hold);
  RUN_TEST(test_release_at_each_phase);
  RUN_TEST(test_release_exactly_at_boundaries_is_not_a_hold);
  RUN_TEST(test_press_one_us_before_release_boundary_counts);
  RUN_TEST(test_no_event_after_release);
  RUN_TEST(test_double_press_fires_once_per_press);
  RUN_TEST(test_very_long_hold_fires_each_event_once);
  RUN_TEST(test_next_due_tracks_thresholds);
  RUN_TEST(test_next_due_when_release_blocks_threshold);
  RUN_TEST(test_wrap_safety_near_half_range);
  RUN_TEST(test_wrap_safety_across_64_bit_overflow);
  return UNITY_END();
}
