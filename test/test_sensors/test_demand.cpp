#include <unity.h>

#include <cstdint>
#include <cstdio>
#include <limits>

#include "e4m/sensors/demand.hpp"
#include "e4m/product_events.hpp"
#include "fake_clock.hpp"
#include "suites.hpp"

namespace {

using e4m::EnvReading;
using e4m::kNaN;
using e4m::OutdoorSource;
using e4m::fakes::FakeClock;
using namespace e4m::sensors;

constexpr uint64_t kSec = 1000000;
constexpr uint64_t kDwell = 900 * kSec;  // the default
constexpr float kInf = std::numeric_limits<float>::infinity();

EnvReading climate(float rh) {
  EnvReading r;
  r.t_c = 21.0f;
  r.rh_pct = rh;
  r.p_pa = 101325.0f;
  r.valid_climate = true;
  return r;
}

EnvReading with_iaq(float rh, float static_iaq) {
  EnvReading r = climate(rh);
  r.iaq = static_iaq;
  r.static_iaq = static_iaq;
  r.iaq_accuracy = 3;
  r.valid_iaq = true;
  return r;
}

EnvReading broken() {
  EnvReading r = climate(50.0f);
  r.valid_climate = false;
  return r;
}

// Season mode with winter all year round: the humidity trigger always uses
// the fixed thresholds, which is what most tests here are about.
void always_in_season(DemandThresholds& th, DemandInputs& in) {
  th.season_on = true;
  th.winter_from = 1;
  th.winter_to = 12;
  in.month = 1;
}

// Tracker driven by a fake clock: feed() stamps the reading with "now".
struct Rig {
  FakeClock clock;
  DemandTracker tracker;
  DemandThresholds th;
  DemandInputs in;

  explicit Rig(uint64_t base_us = 0) {
    clock.advance_us(base_us);
    always_in_season(th, in);
  }

  EnvReading feed(EnvReading r) {
    tracker.update(clock.now_us(), r, th, in);
    return r;
  }
  EnvReading after(uint64_t us, const EnvReading& r) {
    clock.advance_us(us);
    return feed(r);
  }
  // The condition observed now and still true one full dwell later.
  EnvReading hold(const EnvReading& r) {
    feed(r);
    return after(th.dwell_s * kSec, r);
  }
};

void expect(const EnvReading& r, int vent, int humid, const char* what) {
  char msg[128];
  std::snprintf(msg, sizeof msg, "%s: want %d/%d, got %d/%d", what, vent,
                humid, r.ventilate, r.humidify);
  TEST_ASSERT_TRUE_MESSAGE(r.ventilate == vent && r.humidify == humid, msg);
}

void test_defaults_are_the_documented_ones() {
  const DemandThresholds t;
  TEST_ASSERT_EQUAL_UINT16(150, t.vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(100, t.vent_iaq_off);
  TEST_ASSERT_EQUAL_UINT8(60, t.vent_rh_on);
  TEST_ASSERT_EQUAL_UINT8(53, t.vent_rh_off);
  TEST_ASSERT_EQUAL_UINT8(37, t.humid_rh_on);
  TEST_ASSERT_EQUAL_UINT8(44, t.humid_rh_off);
  TEST_ASSERT_EQUAL_UINT16(900, t.dwell_s);
  // Humidity never triggers until an outdoor source or the season is set.
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(OutdoorSource::None),
                          static_cast<uint8_t>(t.out_src));
  TEST_ASSERT_FALSE(t.season_on);
  TEST_ASSERT_EQUAL_UINT8(70, t.wall_factor_pct);
  TEST_ASSERT_EQUAL_UINT32(7200, t.out_max_age_s);
  TEST_ASSERT_EQUAL_UINT8(11, t.winter_from);
  TEST_ASSERT_EQUAL_UINT8(3, t.winter_to);
}

void test_the_first_valid_reading_is_off_not_unknown() {
  Rig r;
  expect(r.feed(climate(80.0f)), 0, 0, "humid");
  Rig dry;
  expect(dry.feed(climate(10.0f)), 0, 0, "dry");
}

void test_unusable_climate_is_unknown() {
  EnvReading no_rh = climate(kNaN);
  EnvReading inf_rh = climate(kInf);
  for (const EnvReading& bad : {broken(), no_rh, inf_rh, EnvReading{}}) {
    Rig r;
    expect(r.feed(bad), -1, -1, "unusable");
  }
}

void test_only_the_two_flags_are_written() {
  Rig r;
  r.th.dwell_s = 0;
  const EnvReading in = with_iaq(30.0f, 200.0f);
  const EnvReading out = r.feed(in);
  expect(out, 1, 1, "both");
  TEST_ASSERT_EQUAL_FLOAT(in.rh_pct, out.rh_pct);
  TEST_ASSERT_EQUAL_FLOAT(in.static_iaq, out.static_iaq);
  TEST_ASSERT_TRUE(out.valid_climate && out.valid_iaq);
}

// --- ventilate ----------------------------------------------------------

void test_vent_rh_on_edge() {
  struct Row {
    float rh;
    int want;
  };
  for (const Row row : {Row{59.0f, 0}, Row{59.9f, 0}, Row{60.0f, 1},
                        Row{60.1f, 1}, Row{100.0f, 1}}) {
    Rig r;
    expect(r.hold(climate(row.rh)), row.want, 0, "rh on edge");
  }
}

void test_vent_rh_off_edge() {
  struct Row {
    float rh;
    int want;
  };
  for (const Row row : {Row{59.9f, 1}, Row{53.1f, 1}, Row{53.0f, 0},
                        Row{52.9f, 0}, Row{45.0f, 0}}) {
    Rig r;
    expect(r.hold(climate(70.0f)), 1, 0, "on first");
    expect(r.hold(climate(row.rh)), row.want, 0, "rh off edge");
  }
}

void test_vent_iaq_on_edge() {
  struct Row {
    float iaq;
    int want;
  };
  for (const Row row : {Row{101.0f, 0}, Row{149.9f, 0}, Row{150.0f, 1},
                        Row{150.1f, 1}, Row{500.0f, 1}}) {
    Rig r;
    expect(r.hold(with_iaq(50.0f, row.iaq)), row.want, 0, "iaq on edge");
  }
}

void test_vent_iaq_off_edge() {
  struct Row {
    float iaq;
    int want;
  };
  for (const Row row : {Row{149.9f, 1}, Row{100.1f, 1}, Row{100.0f, 0},
                        Row{99.9f, 0}, Row{0.0f, 0}}) {
    Rig r;
    expect(r.hold(with_iaq(50.0f, 200.0f)), 1, 0, "on first");
    expect(r.hold(with_iaq(50.0f, row.iaq)), row.want, 0, "iaq off edge");
  }
}

void test_vent_turns_on_by_either_source_and_off_only_by_both() {
  Rig r;
  r.th.dwell_s = 0;
  expect(r.feed(with_iaq(70.0f, 20.0f)), 1, 0, "rh alone");
  expect(r.feed(with_iaq(56.0f, 20.0f)), 1, 0, "rh in between");
  expect(r.feed(with_iaq(50.0f, 120.0f)), 1, 0, "iaq in between");
  expect(r.feed(with_iaq(50.0f, 200.0f)), 1, 0, "iaq takes over");
  expect(r.feed(with_iaq(70.0f, 20.0f)), 1, 0, "rh takes over");
  expect(r.feed(with_iaq(53.0f, 100.0f)), 0, 0, "both at off");
  expect(r.feed(with_iaq(50.0f, 150.0f)), 1, 0, "iaq alone");
}

void test_condition_may_move_between_sources_during_the_dwell() {
  Rig r;
  r.feed(with_iaq(70.0f, 20.0f));
  r.after(kDwell / 2, with_iaq(50.0f, 200.0f));
  expect(r.after(kDwell / 2, with_iaq(70.0f, 200.0f)), 1, 0, "either held");
}

void test_static_iaq_is_preferred_and_iaq_is_the_fallback() {
  Rig r;
  r.th.dwell_s = 0;
  EnvReading e = with_iaq(50.0f, 20.0f);
  e.iaq = 400.0f;
  expect(r.feed(e), 0, 0, "static wins");
  e.static_iaq = kNaN;
  expect(r.feed(e), 1, 0, "iaq fallback");
  e.static_iaq = 20.0f;
  expect(r.feed(e), 0, 0, "static wins on the way off too");
}

void test_without_valid_iaq_only_humidity_counts() {
  Rig r;
  r.th.dwell_s = 0;
  EnvReading e = with_iaq(50.0f, 400.0f);
  e.valid_iaq = false;  // stabilising, or a build without IAQ
  expect(r.feed(e), 0, 0, "high iaq ignored");
  EnvReading none = with_iaq(50.0f, 400.0f);
  none.iaq = kNaN;
  none.static_iaq = kNaN;
  expect(r.feed(none), 0, 0, "no finite value");
  // Once on by IAQ, losing IAQ leaves humidity to decide.
  expect(r.feed(with_iaq(50.0f, 200.0f)), 1, 0, "on by iaq");
  EnvReading lost = climate(56.0f);
  expect(r.feed(lost), 1, 0, "rh in between holds");
  expect(r.feed(climate(53.0f)), 0, 0, "rh at off ends it");
}

// --- humidify -----------------------------------------------------------

void test_humidify_on_edge() {
  struct Row {
    float rh;
    int want;
  };
  for (const Row row : {Row{45.0f, 0}, Row{37.1f, 0}, Row{37.0f, 1},
                        Row{36.9f, 1}, Row{0.0f, 1}}) {
    Rig r;
    expect(r.hold(climate(row.rh)), 0, row.want, "humid on edge");
  }
}

void test_humidify_off_edge() {
  struct Row {
    float rh;
    int want;
  };
  for (const Row row : {Row{37.1f, 1}, Row{43.9f, 1}, Row{44.0f, 0},
                        Row{44.1f, 0}, Row{55.0f, 0}}) {
    Rig r;
    expect(r.hold(climate(20.0f)), 0, 1, "on first");
    expect(r.hold(climate(row.rh)), 0, row.want, "humid off edge");
  }
}

void test_the_flags_are_independent() {
  Rig r;
  expect(r.hold(with_iaq(30.0f, 200.0f)), 1, 1, "dry and stale air");
  expect(r.hold(with_iaq(55.0f, 200.0f)), 1, 0, "humid ends alone");
  expect(r.hold(with_iaq(30.0f, 50.0f)), 0, 1, "vent ends alone");
}

// --- dwell --------------------------------------------------------------

void test_nothing_flips_before_the_full_dwell() {
  for (const float rh : {70.0f, 20.0f}) {
    const bool vent = rh > 50.0f;
    Rig r;
    r.feed(climate(rh));
    expect(r.after(kDwell - 1, climate(rh)), 0, 0, "1 us early");
    expect(r.after(1, climate(rh)), vent, !vent, "on time");
    r.feed(climate(50.0f));  // the off condition of both starts here
    expect(r.after(kDwell - 1, climate(50.0f)), vent, !vent, "off early");
    expect(r.after(1, climate(50.0f)), 0, 0, "off on time");
  }
}

// The way back is timed from the flip: each state lasts at least the dwell,
// even when the opposite condition is met from the next reading on.
void test_each_state_lasts_at_least_the_dwell() {
  struct Row {
    float on;
    float off;
    bool vent;
  };
  for (const Row row : {Row{70.0f, 50.0f, true}, Row{20.0f, 50.0f, false}}) {
    Rig r;
    expect(r.hold(climate(row.on)), row.vent, !row.vent, "flipped on");
    // Feeds `rh` every 3 s until the flag differs from `was`; returns the time.
    const auto lasts = [&](float rh, int was) {
      uint64_t held = 0;
      int flag = was;
      while (flag == was && held < 2 * kDwell) {
        const EnvReading e = r.after(3 * kSec, climate(rh));
        flag = row.vent ? e.ventilate : e.humidify;
        held += 3 * kSec;
      }
      return held;
    };
    const uint64_t on_for = lasts(row.off, 1);
    TEST_ASSERT_TRUE(on_for >= kDwell && on_for <= kDwell + 3 * kSec);
    const uint64_t off_for = lasts(row.on, 0);
    TEST_ASSERT_TRUE(off_for >= kDwell && off_for <= kDwell + 3 * kSec);
  }
}

void test_many_samples_do_not_shorten_the_dwell() {
  Rig r;
  r.feed(climate(70.0f));
  for (int i = 0; i < 299; ++i) {
    expect(r.after(3 * kSec, climate(70.0f)), 0, 0, "still waiting");
  }
  expect(r.after(3 * kSec, climate(70.0f)), 1, 0, "900 s");
}

void test_one_sample_in_between_restarts_the_timer() {
  struct Row {
    float cond;
    float between;
    bool vent;
  };
  for (const Row row : {Row{70.0f, 56.0f, true}, Row{20.0f, 40.0f, false}}) {
    Rig r;
    r.feed(climate(row.cond));
    r.after(200 * kSec, climate(row.cond));
    r.after(5 * kSec, climate(row.between));
    r.after(5 * kSec, climate(row.cond));  // restarts here
    expect(r.after(kDwell - 1, climate(row.cond)), 0, 0, "restarted");
    expect(r.after(1, climate(row.cond)), row.vent, !row.vent, "then on");
  }
}

void test_an_interrupted_switch_off_restarts_too() {
  struct Row {
    float on;
    float off;
    float between;
    bool vent;
  };
  for (const Row row :
       {Row{70.0f, 50.0f, 56.0f, true}, Row{20.0f, 50.0f, 40.0f, false},
        Row{70.0f, 50.0f, 70.0f, true}, Row{20.0f, 50.0f, 20.0f, false}}) {
    Rig r;
    r.hold(climate(row.on));
    r.feed(climate(row.off));
    r.after(250 * kSec, climate(row.between));
    r.after(5 * kSec, climate(row.off));
    expect(r.after(kDwell - 1, climate(row.off)), row.vent, !row.vent,
           "restarted");
    expect(r.after(1, climate(row.off)), 0, 0, "then off");
  }
}

void test_in_between_values_hold_the_state_forever() {
  Rig off;
  for (int i = 0; i < 100; ++i) {
    expect(off.after(kDwell, climate(56.0f)), 0, 0, "stays off");
    expect(off.after(kDwell, climate(40.0f)), 0, 0, "stays off");
  }
  Rig vent;
  vent.hold(climate(70.0f));
  Rig humid;
  humid.hold(climate(20.0f));
  for (int i = 0; i < 100; ++i) {
    expect(vent.after(kDwell, climate(56.0f)), 1, 0, "vent stays on");
    expect(humid.after(kDwell, climate(40.0f)), 0, 1, "humid stays on");
  }
}

void test_invalid_data_resets_state_and_timers() {
  Rig r;
  expect(r.hold(with_iaq(20.0f, 200.0f)), 1, 1, "both on");
  expect(r.after(kSec, broken()), -1, -1, "unknown");
  expect(r.after(kSec, climate(kNaN)), -1, -1, "unknown");
  // Back with in-between values: off, not the old state.
  expect(r.after(kSec, climate(56.0f)), 0, 0, "off again");
  expect(r.after(kSec, climate(40.0f)), 0, 0, "off again");

  // A half-served dwell is forgotten as well.
  r.feed(climate(70.0f));
  r.after(250 * kSec, climate(70.0f));
  r.after(kSec, broken());
  r.after(kSec, climate(70.0f));
  expect(r.after(kDwell - 1, climate(70.0f)), 0, 0, "full dwell again");
  expect(r.after(1, climate(70.0f)), 1, 0, "on");
}

void test_reset_forgets_state_and_timers() {
  Rig r;
  r.hold(climate(70.0f));
  r.tracker.reset();
  expect(r.after(kSec, climate(56.0f)), 0, 0, "state gone");
  r.feed(climate(20.0f));
  r.after(250 * kSec, climate(20.0f));
  r.tracker.reset();
  expect(r.after(60 * kSec, climate(20.0f)), 0, 0, "timer gone");
}

void test_dwell_zero_switches_on_the_same_reading() {
  Rig r;
  r.th.dwell_s = 0;
  expect(r.feed(climate(70.0f)), 1, 0, "vent on");
  expect(r.feed(climate(53.0f)), 0, 0, "vent off");
  expect(r.feed(climate(37.0f)), 0, 1, "humid on");
  expect(r.feed(climate(44.0f)), 0, 0, "humid off");
  expect(r.feed(climate(56.0f)), 0, 0, "between stays off");
}

void test_the_longest_dwell_is_not_truncated() {
  Rig r;
  r.th.dwell_s = 3600;
  r.feed(climate(70.0f));
  expect(r.after(3600 * kSec - 1, climate(70.0f)), 0, 0, "early");
  expect(r.after(1, climate(70.0f)), 1, 0, "on time");
}

// --- live settings ------------------------------------------------------

void test_a_threshold_change_keeps_the_state() {
  Rig r;
  r.hold(climate(66.0f));
  r.th.vent_rh_on = 80;  // 66 % is now in between
  expect(r.after(kSec, climate(66.0f)), 1, 0, "no glitch");
  expect(r.after(10 * kDwell, climate(66.0f)), 1, 0, "holds");
  r.th.vent_rh_on = 75;
  r.th.vent_rh_off = 70;  // 66 % is now below: off, after the dwell
  expect(r.after(kSec, climate(66.0f)), 1, 0, "dwell applies");
  expect(r.after(kDwell, climate(66.0f)), 0, 0, "off");
}

void test_a_threshold_change_applies_to_the_pending_timer() {
  Rig keeps;
  keeps.feed(climate(70.0f));
  keeps.clock.advance_us(kDwell - 100 * kSec);
  keeps.th.vent_rh_on = 68;  // still met: the timer runs on
  keeps.feed(climate(70.0f));
  expect(keeps.after(100 * kSec, climate(70.0f)), 1, 0, "kept");

  Rig drops;
  drops.feed(climate(70.0f));
  drops.clock.advance_us(200 * kSec);
  drops.th.vent_rh_on = 75;  // no longer met: the timer restarts
  drops.feed(climate(70.0f));
  drops.th.vent_rh_on = DemandThresholds{}.vent_rh_on;
  expect(drops.after(kDwell - 100 * kSec, climate(70.0f)), 0, 0, "restarted");
}

void test_every_threshold_is_read_from_the_settings() {
  Rig r;
  r.th = DemandThresholds{300, 200, 80, 70, 20, 25, 0};
  always_in_season(r.th, r.in);
  expect(r.feed(with_iaq(79.0f, 299.0f)), 0, 0, "below vent");
  expect(r.feed(with_iaq(50.0f, 300.0f)), 1, 0, "iaq on");
  expect(r.feed(with_iaq(50.0f, 201.0f)), 1, 0, "iaq above off");
  expect(r.feed(with_iaq(70.0f, 200.0f)), 0, 0, "off");
  expect(r.feed(climate(80.0f)), 1, 0, "rh on");
  expect(r.feed(climate(21.0f)), 0, 0, "above humid on");
  expect(r.feed(climate(20.0f)), 0, 1, "humid on");
  expect(r.feed(climate(24.9f)), 0, 1, "below humid off");
  expect(r.feed(climate(25.0f)), 0, 0, "humid off");
}

void test_a_new_dwell_applies_to_a_running_timer() {
  Rig r;
  r.feed(climate(70.0f));
  r.th.dwell_s = 60;
  expect(r.after(60 * kSec, climate(70.0f)), 1, 0, "shortened");
  r.feed(climate(50.0f));
  r.th.dwell_s = 600;
  expect(r.after(60 * kSec, climate(50.0f)), 1, 0, "lengthened");
  expect(r.after(540 * kSec, climate(50.0f)), 0, 0, "off");
}

// --- clock --------------------------------------------------------------

void test_timing_is_exact_around_large_clock_values() {
  const uint64_t ms_wrap = (uint64_t{1} << 32) * 1000;  // 2^32 ms in us
  const uint64_t half = uint64_t{1} << 63;
  const uint64_t full = std::numeric_limits<uint64_t>::max();
  for (const uint64_t edge : {ms_wrap, half, full}) {
    // Start before, at and right after the edge.
    for (const uint64_t base : {edge - 150 * kSec, edge, edge + 1}) {
      Rig r(base);
      r.feed(climate(70.0f));
      expect(r.after(kDwell - 1, climate(70.0f)), 0, 0, "early");
      expect(r.after(1, climate(70.0f)), 1, 0, "on time");
      r.feed(climate(20.0f));
      expect(r.after(kDwell - 1, climate(20.0f)), 1, 0, "early 2");
      expect(r.after(1, climate(20.0f)), 0, 1, "on time 2");
    }
  }
}

void test_time_going_backwards_restarts_instead_of_flipping() {
  DemandTracker t;
  DemandThresholds th;
  DemandInputs in;
  always_in_season(th, in);
  EnvReading r = climate(70.0f);
  t.update(1000 * kSec, r, th, in);
  t.update(500 * kSec, r, th, in);
  TEST_ASSERT_EQUAL_INT8(0, r.ventilate);
  t.update(500 * kSec + kDwell - 1, r, th, in);
  TEST_ASSERT_EQUAL_INT8(0, r.ventilate);
  t.update(500 * kSec + kDwell, r, th, in);
  TEST_ASSERT_EQUAL_INT8(1, r.ventilate);
}

}  // namespace

void run_demand_tests() {
  RUN_TEST(test_defaults_are_the_documented_ones);
  RUN_TEST(test_the_first_valid_reading_is_off_not_unknown);
  RUN_TEST(test_unusable_climate_is_unknown);
  RUN_TEST(test_only_the_two_flags_are_written);
  RUN_TEST(test_vent_rh_on_edge);
  RUN_TEST(test_vent_rh_off_edge);
  RUN_TEST(test_vent_iaq_on_edge);
  RUN_TEST(test_vent_iaq_off_edge);
  RUN_TEST(test_vent_turns_on_by_either_source_and_off_only_by_both);
  RUN_TEST(test_condition_may_move_between_sources_during_the_dwell);
  RUN_TEST(test_static_iaq_is_preferred_and_iaq_is_the_fallback);
  RUN_TEST(test_without_valid_iaq_only_humidity_counts);
  RUN_TEST(test_humidify_on_edge);
  RUN_TEST(test_humidify_off_edge);
  RUN_TEST(test_the_flags_are_independent);
  RUN_TEST(test_nothing_flips_before_the_full_dwell);
  RUN_TEST(test_each_state_lasts_at_least_the_dwell);
  RUN_TEST(test_many_samples_do_not_shorten_the_dwell);
  RUN_TEST(test_one_sample_in_between_restarts_the_timer);
  RUN_TEST(test_an_interrupted_switch_off_restarts_too);
  RUN_TEST(test_in_between_values_hold_the_state_forever);
  RUN_TEST(test_invalid_data_resets_state_and_timers);
  RUN_TEST(test_reset_forgets_state_and_timers);
  RUN_TEST(test_dwell_zero_switches_on_the_same_reading);
  RUN_TEST(test_the_longest_dwell_is_not_truncated);
  RUN_TEST(test_a_threshold_change_keeps_the_state);
  RUN_TEST(test_a_threshold_change_applies_to_the_pending_timer);
  RUN_TEST(test_every_threshold_is_read_from_the_settings);
  RUN_TEST(test_a_new_dwell_applies_to_a_running_timer);
  RUN_TEST(test_timing_is_exact_around_large_clock_values);
  RUN_TEST(test_time_going_backwards_restarts_instead_of_flipping);
}
