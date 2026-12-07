#include <unity.h>

#include <cstddef>
#include <cstdint>
#include <optional>

#include "e4m/status_led/frame.hpp"
#include "e4m/status_led/patterns.hpp"
#include "e4m/status_led/render.hpp"
#include "e4m/status_led/state.hpp"
#include "e4m/status_led/table.hpp"

using e4m::status_led::Frame;
using e4m::status_led::Led;
using e4m::status_led::Rendered;
using e4m::status_led::State;
using e4m::status_led::StateSet;
using e4m::status_led::render;
namespace patterns = e4m::status_led::patterns;
namespace tbl = e4m::status_led::table;

namespace {

constexpr uint64_t kMs = 1000;
constexpr uint64_t kSec = 1000 * kMs;
// Full-scale channel value at the brightness cap: 255 * 20 %.
constexpr uint8_t kCapChannel = 51;

// Independent priority list, highest first.
constexpr State kOrder[] = {
    State::OtaInProgress, State::ResetArmed, State::SetupMode,
    State::WifiConnecting, State::HvacLinkDown, State::AllUp, State::Error,
};

StateSet only(State s) { return StateSet().with(s); }

size_t index_of(State s) { return static_cast<size_t>(s); }

bool same(Frame a, Frame b) { return a == b; }

bool is_black(Frame f) { return f.r == 0 && f.g == 0 && f.b == 0; }

uint8_t max_channel(Frame f) {
  uint8_t m = f.r;
  if (f.g > m) m = f.g;
  if (f.b > m) m = f.b;
  return m;
}

// Oracle: the highest state allowed to show at `now`, if any.
bool oracle_winner(uint8_t mask, bool enabled, uint64_t now, uint64_t since,
                   State& out) {
  for (size_t i = 0; i < 7; ++i) {
    if (((mask >> i) & 1u) == 0) continue;
    const State s = kOrder[i];
    if (!enabled && s != State::OtaInProgress && s != State::ResetArmed) {
      continue;
    }
    if (s == State::AllUp && now - since >= tbl::kAllUpHoldUs) continue;
    out = s;
    return true;
  }
  return false;
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_state_set_bits_and_masking() {
  for (size_t i = 0; i < 7; ++i) {
    const uint8_t bit = static_cast<uint8_t>(1u << i);
    TEST_ASSERT_TRUE(StateSet::from_bits(bit).has(kOrder[i]));
    TEST_ASSERT_EQUAL_UINT8(bit, StateSet::from_bits(bit).bits());
  }
  TEST_ASSERT_EQUAL_UINT8(0x7F, StateSet::from_bits(0xFF).bits());
  TEST_ASSERT_TRUE(StateSet().empty());
}

void test_priority_resolution_for_every_subset() {
  const uint64_t since = 1 * kSec;
  const uint64_t times[] = {1 * kSec, 2 * kSec, 3 * kSec + 500 * kMs,
                            4 * kSec, 10 * kSec};
  const bool modes[] = {true, false};
  for (unsigned mask = 0; mask < 128; ++mask) {
    for (bool enabled : modes) {
      for (uint64_t now : times) {
        const Rendered got = render(StateSet::from_bits(
                                        static_cast<uint8_t>(mask)),
                                    enabled, now, since);
        State winner{};
        if (oracle_winner(static_cast<uint8_t>(mask), enabled, now, since,
                          winner)) {
          const Rendered want = render(only(winner), enabled, now, since);
          TEST_ASSERT_TRUE_MESSAGE(same(got.frame, want.frame), "frame");
          TEST_ASSERT_EQUAL_UINT64(want.next_change_us.has_value(),
                                   got.next_change_us.has_value());
          if (want.next_change_us) {
            TEST_ASSERT_EQUAL_UINT64(*want.next_change_us,
                                     *got.next_change_us);
          }
        } else {
          TEST_ASSERT_TRUE_MESSAGE(is_black(got.frame), "expected off");
          TEST_ASSERT_FALSE(got.next_change_us.has_value());
        }
      }
    }
  }
}

void test_empty_set_is_off() {
  TEST_ASSERT_TRUE(is_black(render(StateSet(), true, 0, 0).frame));
  TEST_ASSERT_TRUE(is_black(render(StateSet(), false, 0, 0).frame));
  TEST_ASSERT_FALSE(render(StateSet(), true, 0, 0).next_change_us.has_value());
}

void test_singleton_frames_at_known_phases() {
  TEST_ASSERT_TRUE(same(render(only(State::OtaInProgress), true, 0, 0).frame,
                        Frame{51, 51, 51}));
  TEST_ASSERT_TRUE(is_black(
      render(only(State::OtaInProgress), true, 125 * kMs, 0).frame));
  TEST_ASSERT_TRUE(same(render(only(State::ResetArmed), true, 7 * kSec + 123,
                               0)
                            .frame,
                        Frame{51, 0, 0}));
  TEST_ASSERT_TRUE(is_black(render(only(State::SetupMode), true, 0, 0).frame));
  TEST_ASSERT_TRUE(same(
      render(only(State::SetupMode), true, 1000 * kMs, 0).frame,
      Frame{0, 0, 51}));
  TEST_ASSERT_TRUE(same(
      render(only(State::WifiConnecting), true, 0, 0).frame,
      Frame{51, 38, 0}));
  TEST_ASSERT_TRUE(same(
      render(only(State::HvacLinkDown), true, 0, 0).frame, Frame{0, 12, 12}));
  TEST_ASSERT_TRUE(same(
      render(only(State::AllUp), true, 2 * kSec, 1 * kSec).frame,
      Frame{0, 12, 0}));
  TEST_ASSERT_TRUE(same(render(only(State::Error), true, 0, 0).frame,
                        Frame{51, 0, 0}));
  TEST_ASSERT_TRUE(
      is_black(render(only(State::Error), true, 200 * kMs, 0).frame));
  TEST_ASSERT_TRUE(same(render(only(State::Error), true, 300 * kMs, 0).frame,
                        Frame{51, 0, 0}));
}

void test_blink_timeline_matches_duty() {
  const tbl::Spec& s = tbl::kSpecs[index_of(State::WifiConnecting)];
  const uint64_t period = uint64_t{s.period_ms} * kMs;
  const uint64_t on = uint64_t{s.on_ms} * kMs;
  for (uint64_t t = 0; t < 3 * period; t += kMs) {
    const bool want_on = (t % period) < on;
    const bool lit = !is_black(
        render(only(State::WifiConnecting), true, t, 0).frame);
    TEST_ASSERT_EQUAL(want_on ? 1 : 0, lit ? 1 : 0);
  }
}

void test_double_blink_timeline() {
  const tbl::Spec& s = tbl::kSpecs[index_of(State::Error)];
  const uint64_t period = uint64_t{s.period_ms} * kMs;
  const uint64_t on = uint64_t{s.on_ms} * kMs;
  for (uint64_t t = 0; t < 3 * period; t += kMs) {
    const uint64_t p = t % period;
    const bool want_on = p < on || (p >= 2 * on && p < 3 * on);
    const bool lit = !is_black(render(only(State::Error), true, t, 0).frame);
    TEST_ASSERT_EQUAL(want_on ? 1 : 0, lit ? 1 : 0);
  }
}

void test_pulse_rises_then_falls() {
  const tbl::Spec& s = tbl::kSpecs[index_of(State::SetupMode)];
  const uint64_t period = uint64_t{s.period_ms} * kMs;
  TEST_ASSERT_EQUAL_UINT8(0, patterns::pulse_level(0, period));
  TEST_ASSERT_EQUAL_UINT8(255, patterns::pulse_level(period / 2, period));
  uint8_t prev = 0;
  for (uint64_t t = 0; t <= period / 2; t += 1 * kMs) {
    const uint8_t lv = patterns::pulse_level(t, period);
    TEST_ASSERT_TRUE(lv >= prev);
    prev = lv;
  }
  for (uint64_t t = period / 2; t < period; t += 1 * kMs) {
    const uint8_t lv = patterns::pulse_level(t, period);
    TEST_ASSERT_TRUE(lv <= prev);
    prev = lv;
  }
  for (uint64_t t = 1; t < period / 2; t += 997) {
    TEST_ASSERT_EQUAL_UINT8(patterns::pulse_level(t, period),
                            patterns::pulse_level(period - t, period));
  }
}

void test_pattern_boundaries() {
  TEST_ASSERT_TRUE(patterns::blink_on(0, 1000, 500));
  TEST_ASSERT_TRUE(patterns::blink_on(499, 1000, 500));
  TEST_ASSERT_FALSE(patterns::blink_on(500, 1000, 500));
  TEST_ASSERT_FALSE(patterns::blink_on(999, 1000, 500));
  TEST_ASSERT_TRUE(patterns::double_blink_on(0, 1500, 150));
  TEST_ASSERT_FALSE(patterns::double_blink_on(150, 1500, 150));
  TEST_ASSERT_TRUE(patterns::double_blink_on(300, 1500, 150));
  TEST_ASSERT_TRUE(patterns::double_blink_on(449, 1500, 150));
  TEST_ASSERT_FALSE(patterns::double_blink_on(450, 1500, 150));
  TEST_ASSERT_FALSE(patterns::double_blink_on(1499, 1500, 150));
}

void test_next_change_hints() {
  TEST_ASSERT_FALSE(render(only(State::ResetArmed), true, 0, 0)
                        .next_change_us.has_value());
  TEST_ASSERT_EQUAL_UINT64(125 * kMs,
                           *render(only(State::OtaInProgress), true, 0, 0)
                                .next_change_us);
  TEST_ASSERT_EQUAL_UINT64(250 * kMs,
                           *render(only(State::OtaInProgress), true,
                                   125 * kMs, 0)
                                .next_change_us);
  TEST_ASSERT_EQUAL_UINT64(150 * kMs,
                           *render(only(State::Error), true, 0, 0)
                                .next_change_us);
  TEST_ASSERT_EQUAL_UINT64(1500 * kMs,
                           *render(only(State::Error), true, 450 * kMs, 0)
                                .next_change_us);
  TEST_ASSERT_EQUAL_UINT64(10 * kMs + tbl::kPulseStepUs,
                           *render(only(State::SetupMode), true, 10 * kMs, 0)
                                .next_change_us);
  TEST_ASSERT_EQUAL_UINT64(4 * kSec,
                           *render(only(State::AllUp), true, 3 * kSec, 1 * kSec)
                                .next_change_us);
}

void test_all_up_expires_after_3_seconds() {
  const uint64_t since = 10 * kSec;
  const StateSet up = only(State::AllUp);
  TEST_ASSERT_TRUE(same(render(up, true, since, since).frame, Frame{0, 12, 0}));
  TEST_ASSERT_TRUE(
      same(render(up, true, since + 2999 * kMs, since).frame, Frame{0, 12, 0}));
  const Rendered off = render(up, true, since + 3000 * kMs, since);
  TEST_ASSERT_TRUE(is_black(off.frame));
  TEST_ASSERT_FALSE(off.next_change_us.has_value());
  const Rendered err = render(up.with(State::Error), true, since + 3000 * kMs,
                              since);
  TEST_ASSERT_TRUE(same(err.frame,
                        render(only(State::Error), true, since + 3000 * kMs, 0)
                            .frame));
}

void test_led_helper_restarts_all_up_timer() {
  Led led;
  const StateSet up = only(State::AllUp);
  Rendered r = led.update(up, true, 10 * kSec);
  TEST_ASSERT_TRUE(same(r.frame, Frame{0, 12, 0}));
  TEST_ASSERT_EQUAL_UINT64(13 * kSec, *r.next_change_us);
  TEST_ASSERT_TRUE(
      same(led.update(up, true, 12999 * kMs).frame, Frame{0, 12, 0}));
  TEST_ASSERT_TRUE(is_black(led.update(up, true, 13 * kSec).frame));
  TEST_ASSERT_TRUE(is_black(led.update(StateSet(), true, 13500 * kMs).frame));
  TEST_ASSERT_TRUE(
      same(led.update(up, true, 14 * kSec).frame, Frame{0, 12, 0}));
  TEST_ASSERT_TRUE(is_black(led.update(up, true, 17 * kSec).frame));
}

void test_disabled_shows_only_ota_and_reset() {
  const uint64_t t = 0;
  TEST_ASSERT_TRUE(
      is_black(render(only(State::SetupMode), false, t, 0).frame));
  TEST_ASSERT_TRUE(is_black(render(only(State::AllUp), false, t, 0).frame));
  TEST_ASSERT_TRUE(
      is_black(render(only(State::WifiConnecting), false, t, 0).frame));
  TEST_ASSERT_TRUE(
      is_black(render(only(State::HvacLinkDown), false, t, 0).frame));
  TEST_ASSERT_TRUE(is_black(render(only(State::Error), false, t, 0).frame));
  TEST_ASSERT_TRUE(same(render(only(State::OtaInProgress), false, t, 0).frame,
                        Frame{51, 51, 51}));
  TEST_ASSERT_TRUE(same(render(only(State::ResetArmed), false, t, 0).frame,
                        Frame{51, 0, 0}));
  const StateSet reset_and_error =
      only(State::ResetArmed).with(State::Error);
  TEST_ASSERT_TRUE(same(render(reset_and_error, false, t, 0).frame,
                        Frame{51, 0, 0}));
  const StateSet ota_and_setup =
      only(State::OtaInProgress).with(State::SetupMode);
  TEST_ASSERT_TRUE(same(render(ota_and_setup, false, t, 0).frame,
                        Frame{51, 51, 51}));
}

void test_brightness_cap_holds_for_all_states_and_times() {
  TEST_ASSERT_TRUE(tbl::kBrightnessCapPct <= 20);
  for (const tbl::Spec& s : tbl::kSpecs) {
    TEST_ASSERT_TRUE(s.pct <= tbl::kBrightnessCapPct);
  }
  uint8_t peak = 0;
  for (unsigned mask = 0; mask < 128; ++mask) {
    for (bool enabled : {true, false}) {
      for (uint64_t t = 0; t < 5 * kSec; t += 3331) {
        const uint8_t m = max_channel(
            render(StateSet::from_bits(static_cast<uint8_t>(mask)), enabled,
                   t, 0)
                .frame);
        TEST_ASSERT_TRUE_MESSAGE(m <= kCapChannel, "brightness cap exceeded");
        if (m > peak) peak = m;
      }
    }
  }
  TEST_ASSERT_EQUAL_UINT8(kCapChannel, peak);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_state_set_bits_and_masking);
  RUN_TEST(test_priority_resolution_for_every_subset);
  RUN_TEST(test_empty_set_is_off);
  RUN_TEST(test_singleton_frames_at_known_phases);
  RUN_TEST(test_blink_timeline_matches_duty);
  RUN_TEST(test_double_blink_timeline);
  RUN_TEST(test_pulse_rises_then_falls);
  RUN_TEST(test_pattern_boundaries);
  RUN_TEST(test_next_change_hints);
  RUN_TEST(test_all_up_expires_after_3_seconds);
  RUN_TEST(test_led_helper_restarts_all_up_timer);
  RUN_TEST(test_disabled_shows_only_ota_and_reset);
  RUN_TEST(test_brightness_cap_holds_for_all_states_and_times);
  return UNITY_END();
}
