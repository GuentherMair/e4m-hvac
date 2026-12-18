#include <unity.h>

#include <cmath>
#include <cstdint>
#include <cstdio>

#include "e4m/sensors/demand.hpp"
#include "e4m/product_events.hpp"
#include "fake_clock.hpp"
#include "suites.hpp"

namespace {

using e4m::EnvReading;
using e4m::kNaN;
using e4m::OutdoorSource;
using e4m::RhGate;
using e4m::fakes::FakeClock;
using namespace e4m::sensors;

constexpr uint64_t kSec = 1000000;
constexpr uint64_t kDwell = 900 * kSec;

EnvReading room(float rh, float t_c = 21.0f) {
  EnvReading r;
  r.t_c = t_c;
  r.rh_pct = rh;
  r.p_pa = 101325.0f;
  r.valid_climate = true;
  return r;
}

EnvReading with_iaq(float rh, float iaq) {
  EnvReading r = room(rh);
  r.iaq = iaq;
  r.static_iaq = iaq;
  r.iaq_accuracy = 3;
  r.valid_iaq = true;
  return r;
}

// Drives the tracker: feed() holds the condition for one full dwell.
struct Rig {
  FakeClock clock;
  DemandTracker tracker;
  DemandThresholds th;
  DemandInputs in;

  Rig() { clock.advance_us(10 * kSec); }

  void outdoor(float c) {
    in.outdoor_c = c;
    in.outdoor_at_us = clock.now_us();
  }
  EnvReading once(EnvReading r) {
    tracker.update(clock.now_us(), r, th, in);
    return r;
  }
  EnvReading hold(const EnvReading& r) {
    once(r);
    clock.advance_us(th.dwell_s * kSec);
    return once(r);
  }
};

void expect_vent(const EnvReading& r, int want, const char* what) {
  char msg[96];
  std::snprintf(msg, sizeof msg, "%s: want %d, got %d", what, want,
                r.ventilate);
  TEST_ASSERT_TRUE_MESSAGE(r.ventilate == want, msg);
}

// --- nothing configured --------------------------------------------------

void test_humidity_never_triggers_without_a_source_or_season() {
  Rig r;
  for (const float rh : {60.0f, 80.0f, 99.0f}) {
    expect_vent(r.hold(room(rh)), 0, "no source, no season");
  }
  r.in.month = 1;  // a known month does not matter either
  expect_vent(r.hold(room(90.0f)), 0, "season off");
}

void test_iaq_still_switches_the_flag_when_nothing_is_configured() {
  Rig r;
  expect_vent(r.hold(with_iaq(30.0f, 200.0f)), 1, "iaq on");
  expect_vent(r.hold(with_iaq(30.0f, 90.0f)), 0, "iaq off");
}

// --- season --------------------------------------------------------------

struct SeasonRow {
  uint8_t from, to;
  int in_months;  // bit m = month m is in season
};

int bits(std::initializer_list<int> months) {
  int b = 0;
  for (int m : months) b |= 1 << m;
  return b;
}

void test_in_winter_covers_both_hemispheres_and_odd_ranges() {
  const SeasonRow rows[] = {
      {11, 3, bits({11, 12, 1, 2, 3})},                    // north
      {5, 9, bits({5, 6, 7, 8, 9})},                       // south
      {10, 5, bits({10, 11, 12, 1, 2, 3, 4, 5})},          // mountains
      {6, 6, bits({6})},                                   // one month
      {1, 12, bits({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12})},
      {12, 1, bits({12, 1})},
      {1, 1, bits({1})},
  };
  for (const SeasonRow& row : rows) {
    for (int m = 1; m <= 12; ++m) {
      const bool want = (row.in_months >> m) & 1;
      char msg[64];
      std::snprintf(msg, sizeof msg, "%u..%u month %d", row.from, row.to, m);
      TEST_ASSERT_EQUAL_MESSAGE(want, in_winter(m, row.from, row.to), msg);
    }
  }
}

void test_in_winter_rejects_unusable_values() {
  TEST_ASSERT_FALSE(in_winter(0, 11, 3));   // clock unknown
  TEST_ASSERT_FALSE(in_winter(13, 11, 3));
  TEST_ASSERT_FALSE(in_winter(1, 0, 3));
  TEST_ASSERT_FALSE(in_winter(1, 11, 13));
  TEST_ASSERT_FALSE(in_winter(1, 0, 0));
}

void test_season_uses_the_fixed_thresholds_inside_the_months_only() {
  Rig r;
  r.th.season_on = true;  // 11..3
  r.in.month = 12;
  expect_vent(r.hold(room(59.9f)), 0, "below 60 in season");
  expect_vent(r.hold(room(60.0f)), 1, "60 in season");
  expect_vent(r.hold(room(53.1f)), 1, "between");
  expect_vent(r.hold(room(53.0f)), 0, "off at 53");

  Rig out;
  out.th.season_on = true;
  out.in.month = 7;
  expect_vent(out.hold(room(90.0f)), 0, "summer");
}

void test_leaving_the_season_ends_the_flag_after_the_dwell() {
  Rig r;
  r.th.season_on = true;
  r.in.month = 3;
  expect_vent(r.hold(room(70.0f)), 1, "on in March");
  r.in.month = 4;
  expect_vent(r.once(room(70.0f)), 1, "dwell applies");
  r.clock.advance_us(kDwell);
  expect_vent(r.once(room(70.0f)), 0, "off in April");
}

void test_season_needs_a_clock() {
  Rig r;
  r.th.season_on = true;
  r.in.month = 0;
  expect_vent(r.hold(room(90.0f)), 0, "no clock");
  r.in.month = 12;
  expect_vent(r.hold(room(90.0f)), 1, "clock set");
}

void test_iaq_ignores_the_season() {
  Rig r;
  r.th.season_on = true;
  r.in.month = 7;
  expect_vent(r.hold(with_iaq(30.0f, 200.0f)), 1, "iaq in summer");
}

// --- the wall limit --------------------------------------------------------

void test_wall_limit_follows_the_documented_table() {
  struct Row {
    float t_out;
    uint8_t f;
    float want;
  };
  const Row rows[] = {
      {10, 70, 65.2f}, {5, 70, 59.3f},  {0, 70, 53.8f},
      {-5, 70, 48.8f}, {-10, 70, 44.3f}, {10, 80, 69.8f},
      {-10, 80, 54.2f},
  };
  for (const Row& row : rows) {
    const float got = wall_rh_limit_pct(21.0f, row.t_out, row.f);
    char msg[64];
    std::snprintf(msg, sizeof msg, "t_out %.0f f %u", row.t_out, row.f);
    TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.2f, row.want, got, msg);
  }
}

void test_wall_limit_edges() {
  // A wall as warm as the room never sweats: 80 % of the room's own limit.
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 80.0f, wall_rh_limit_pct(21.0f, 21.0f, 70));
  TEST_ASSERT_TRUE(std::isnan(wall_rh_limit_pct(kNaN, 0.0f, 70)));
  TEST_ASSERT_TRUE(std::isnan(wall_rh_limit_pct(21.0f, kNaN, 70)));
  // A colder wall (smaller factor) lowers the limit.
  TEST_ASSERT_TRUE(wall_rh_limit_pct(21, 0, 50) < wall_rh_limit_pct(21, 0, 70));
}

// --- outdoor temperature ---------------------------------------------------

Rig outdoor_rig(float t_out) {
  Rig r;
  r.th.out_src = OutdoorSource::Mqtt;
  r.outdoor(t_out);
  return r;
}

void test_the_limit_falls_with_the_outdoor_temperature() {
  struct Row {
    float t_out;
    float rh_on;   // lowest humidity that switches on
    float rh_off;  // just below: stays off
  };
  // 21 C, f 70: limits 59.3 at 5 C, 53.8 at 0 C, 48.8 at -5 C.
  const Row rows[] = {{5, 59.5f, 59.0f}, {0, 54.0f, 53.5f}, {-5, 49.0f, 48.5f}};
  for (const Row& row : rows) {
    Rig on = outdoor_rig(row.t_out);
    expect_vent(on.hold(room(row.rh_on)), 1, "at the limit");
    Rig off = outdoor_rig(row.t_out);
    expect_vent(off.hold(room(row.rh_off)), 0, "below the limit");
  }
}

void test_mild_weather_keeps_the_fixed_ceiling() {
  // 10 C outside gives 65 %, but vent_rh_on (60) is the ceiling.
  Rig r = outdoor_rig(10.0f);
  expect_vent(r.hold(room(59.9f)), 0, "below the ceiling");
  expect_vent(r.hold(room(60.0f)), 1, "at the ceiling");
}

void test_the_limit_has_a_floor() {
  // -30 C would ask for 30 %: the floor is 45 %.
  Rig r = outdoor_rig(-30.0f);
  expect_vent(r.hold(room(44.9f)), 0, "below the floor");
  expect_vent(r.hold(room(45.0f)), 1, "at the floor");
}

void test_the_off_threshold_keeps_the_fixed_gap() {
  // -5 C: on at 48.8, off 7 points lower (60 - 53) at 41.8.
  Rig r = outdoor_rig(-5.0f);
  expect_vent(r.hold(room(50.0f)), 1, "on");
  expect_vent(r.hold(room(42.0f)), 1, "between");
  expect_vent(r.hold(room(41.7f)), 0, "off");
}

void test_warm_outdoor_air_does_not_help() {
  // 21 C / 62 % has a dew point of 13.7 C: 18 C outside holds more water.
  Rig r = outdoor_rig(18.0f);
  expect_vent(r.hold(room(62.0f)), 0, "outdoor not drier");
  // 90 % has a dew point of 19.3 C: now 18 C outside is drier.
  expect_vent(r.hold(room(90.0f)), 1, "outdoor drier");
}

void test_warming_up_ends_the_flag() {
  Rig r = outdoor_rig(-5.0f);
  expect_vent(r.hold(room(60.0f)), 1, "on in the cold");
  r.outdoor(18.0f);  // now above the 60 % dew point of 12.9 C
  expect_vent(r.once(room(60.0f)), 1, "dwell applies");
  r.clock.advance_us(kDwell);
  r.outdoor(18.0f);
  expect_vent(r.once(room(60.0f)), 0, "off");
}

void test_the_wall_factor_is_a_setting() {
  Rig warm = outdoor_rig(-5.0f);
  warm.th.wall_factor_pct = 80;  // limit 57.8
  expect_vent(warm.hold(room(57.0f)), 0, "f 80, below");
  expect_vent(warm.hold(room(58.0f)), 1, "f 80, above");
  Rig cold = outdoor_rig(-5.0f);
  cold.th.wall_factor_pct = 60;  // colder wall: lower limit
  expect_vent(cold.hold(room(46.0f)), 1, "f 60");
}

void test_the_room_temperature_matters() {
  // A warmer room holds more water at the same RH: the limit is lower
  // (55.6 % at 19 C, 51.3 % at 24 C, outdoors 0 C).
  Rig cool = outdoor_rig(0.0f);
  expect_vent(cool.hold(room(52.0f, 19.0f)), 0, "19 C room");
  Rig warm = outdoor_rig(0.0f);
  expect_vent(warm.hold(room(52.0f, 24.0f)), 1, "24 C room");
}

// --- missing or stale feed -------------------------------------------------

void test_no_value_yet_means_no_humidity_trigger() {
  Rig r;
  r.th.out_src = OutdoorSource::Rest;
  r.in.outdoor_c = kNaN;
  expect_vent(r.hold(room(90.0f)), 0, "never received");
  expect_vent(r.hold(with_iaq(40.0f, 200.0f)), 1, "iaq still works");
}

void test_a_value_is_fresh_up_to_the_age_limit_and_stale_after() {
  Rig r = outdoor_rig(-5.0f);
  r.th.out_max_age_s = 600;
  r.clock.advance_us(600 * kSec);
  TEST_ASSERT_EQUAL_FLOAT(-5.0f, r.once(room(60.0f)).outdoor_c);
  r.clock.advance_us(1);
  TEST_ASSERT_TRUE(std::isnan(r.once(room(60.0f)).outdoor_c));
}

void test_staleness_ends_the_humidity_flag_after_the_dwell() {
  Rig r = outdoor_rig(-5.0f);  // default age limit: 2 h
  expect_vent(r.hold(room(60.0f)), 1, "fresh");
  r.th.out_max_age_s = 600;  // the value is 900 s old: stale
  expect_vent(r.once(room(60.0f)), 1, "dwell applies");
  r.clock.advance_us(kDwell);
  expect_vent(r.once(room(60.0f)), 0, "stale: humidity trigger off");
}

void test_a_new_value_revives_the_trigger() {
  Rig r = outdoor_rig(-5.0f);
  r.th.out_max_age_s = 3600;
  r.clock.advance_us(4000 * kSec);
  expect_vent(r.hold(room(60.0f)), 0, "stale");
  r.outdoor(-5.0f);
  expect_vent(r.hold(room(60.0f)), 1, "fresh again");
}

void test_zero_max_age_never_goes_stale() {
  Rig r = outdoor_rig(-5.0f);
  r.th.out_max_age_s = 0;
  r.clock.advance_us(1000 * 3600 * kSec);
  expect_vent(r.hold(room(60.0f)), 1, "still fresh");
}

void test_a_stale_feed_leaves_iaq_in_charge() {
  Rig r = outdoor_rig(-5.0f);
  r.th.out_max_age_s = 600;
  r.clock.advance_us(700 * kSec);
  expect_vent(r.hold(with_iaq(70.0f, 200.0f)), 1, "iaq on");
  expect_vent(r.hold(with_iaq(70.0f, 90.0f)), 0, "humid ignored, iaq off");
}

void test_the_season_is_ignored_while_a_source_is_set() {
  Rig r;
  r.th.out_src = OutdoorSource::Mqtt;
  r.th.season_on = true;
  r.in.month = 12;
  r.in.outdoor_c = kNaN;  // no feed: not even winter helps
  expect_vent(r.hold(room(90.0f)), 0, "winter, feed missing");
  r.in.month = 7;
  r.outdoor(-5.0f);
  expect_vent(r.hold(room(60.0f)), 1, "summer month, cold feed");
}

// --- what the reading carries ----------------------------------------------

void test_the_reading_reports_a_usable_outdoor_value_only() {
  Rig r = outdoor_rig(-3.5f);
  TEST_ASSERT_EQUAL_FLOAT(-3.5f, r.once(room(50.0f)).outdoor_c);

  Rig none;
  TEST_ASSERT_TRUE(std::isnan(none.once(room(50.0f)).outdoor_c));

  Rig stale = outdoor_rig(-3.5f);
  stale.th.out_max_age_s = 60;
  stale.clock.advance_us(61 * kSec);
  TEST_ASSERT_TRUE(std::isnan(stale.once(room(50.0f)).outdoor_c));

  Rig bad = outdoor_rig(-3.5f);
  EnvReading broken = room(50.0f);
  broken.valid_climate = false;
  TEST_ASSERT_TRUE(std::isnan(bad.once(broken).outdoor_c));
}

void test_season_mode_does_not_report_an_outdoor_value() {
  Rig r;
  r.th.season_on = true;
  r.in.month = 12;
  r.in.outdoor_c = -3.5f;
  r.in.outdoor_at_us = r.clock.now_us();
  TEST_ASSERT_TRUE(std::isnan(r.once(room(50.0f)).outdoor_c));
}

// --- why humidity counts or not (RhGate) ------------------------------------

void test_the_gate_says_nothing_is_configured() {
  Rig r;
  TEST_ASSERT_TRUE(r.once(room(50.0f)).rh_gate == RhGate::NoSource);
  r.in.month = 12;  // a known month changes nothing while the season is off
  TEST_ASSERT_TRUE(r.once(room(50.0f)).rh_gate == RhGate::NoSource);
}

void test_the_gate_follows_the_season() {
  Rig r;
  r.th.season_on = true;
  r.in.month = 7;
  TEST_ASSERT_TRUE(r.once(room(50.0f)).rh_gate == RhGate::Summer);
  r.in.month = 0;
  TEST_ASSERT_TRUE(r.once(room(50.0f)).rh_gate == RhGate::NoClock);
  r.in.month = 12;
  TEST_ASSERT_TRUE(r.once(room(50.0f)).rh_gate == RhGate::Active);
}

void test_the_gate_follows_the_outdoor_feed() {
  Rig none;
  none.th.out_src = OutdoorSource::Rest;
  TEST_ASSERT_TRUE(none.once(room(50.0f)).rh_gate == RhGate::NoValue);

  Rig cold = outdoor_rig(-3.5f);
  TEST_ASSERT_TRUE(cold.once(room(50.0f)).rh_gate == RhGate::Active);

  Rig stale = outdoor_rig(-3.5f);
  stale.th.out_max_age_s = 60;
  stale.clock.advance_us(61 * kSec);
  TEST_ASSERT_TRUE(stale.once(room(50.0f)).rh_gate == RhGate::NoValue);

  // 21 C and 50 % have a dew point near 10 C: warmer outdoor air closes it.
  Rig warm = outdoor_rig(25.0f);
  TEST_ASSERT_TRUE(warm.once(room(50.0f)).rh_gate == RhGate::Warm);
  Rig mild = outdoor_rig(9.0f);
  TEST_ASSERT_TRUE(mild.once(room(50.0f)).rh_gate == RhGate::Active);
}

void test_a_source_wins_over_the_season_in_the_gate() {
  Rig r = outdoor_rig(25.0f);
  r.th.season_on = true;
  r.in.month = 12;
  TEST_ASSERT_TRUE(r.once(room(50.0f)).rh_gate == RhGate::Warm);
}

void test_the_gate_is_unknown_without_usable_climate_data() {
  Rig r = outdoor_rig(-3.5f);
  EnvReading broken = room(50.0f);
  broken.valid_climate = false;
  TEST_ASSERT_TRUE(r.once(broken).rh_gate == RhGate::Unknown);
  TEST_ASSERT_TRUE(r.once(room(50.0f)).rh_gate == RhGate::Active);
}

void test_the_gate_does_not_depend_on_iaq_or_the_flag() {
  Rig r;
  TEST_ASSERT_TRUE(r.once(with_iaq(30.0f, 200.0f)).rh_gate == RhGate::NoSource);
  expect_vent(r.hold(with_iaq(30.0f, 200.0f)), 1, "iaq alone switches");
  TEST_ASSERT_TRUE(r.once(with_iaq(30.0f, 200.0f)).rh_gate == RhGate::NoSource);
}

void test_humidify_is_not_affected() {
  Rig r;
  TEST_ASSERT_EQUAL_INT8(1, r.hold(room(30.0f)).humidify);
  Rig o = outdoor_rig(-5.0f);
  TEST_ASSERT_EQUAL_INT8(1, o.hold(room(30.0f)).humidify);
}

}  // namespace

void run_demand_outdoor_tests() {
  RUN_TEST(test_humidity_never_triggers_without_a_source_or_season);
  RUN_TEST(test_iaq_still_switches_the_flag_when_nothing_is_configured);
  RUN_TEST(test_in_winter_covers_both_hemispheres_and_odd_ranges);
  RUN_TEST(test_in_winter_rejects_unusable_values);
  RUN_TEST(test_season_uses_the_fixed_thresholds_inside_the_months_only);
  RUN_TEST(test_leaving_the_season_ends_the_flag_after_the_dwell);
  RUN_TEST(test_season_needs_a_clock);
  RUN_TEST(test_iaq_ignores_the_season);
  RUN_TEST(test_wall_limit_follows_the_documented_table);
  RUN_TEST(test_wall_limit_edges);
  RUN_TEST(test_the_limit_falls_with_the_outdoor_temperature);
  RUN_TEST(test_mild_weather_keeps_the_fixed_ceiling);
  RUN_TEST(test_the_limit_has_a_floor);
  RUN_TEST(test_the_off_threshold_keeps_the_fixed_gap);
  RUN_TEST(test_warm_outdoor_air_does_not_help);
  RUN_TEST(test_warming_up_ends_the_flag);
  RUN_TEST(test_the_wall_factor_is_a_setting);
  RUN_TEST(test_the_room_temperature_matters);
  RUN_TEST(test_no_value_yet_means_no_humidity_trigger);
  RUN_TEST(test_a_value_is_fresh_up_to_the_age_limit_and_stale_after);
  RUN_TEST(test_staleness_ends_the_humidity_flag_after_the_dwell);
  RUN_TEST(test_a_new_value_revives_the_trigger);
  RUN_TEST(test_zero_max_age_never_goes_stale);
  RUN_TEST(test_a_stale_feed_leaves_iaq_in_charge);
  RUN_TEST(test_the_season_is_ignored_while_a_source_is_set);
  RUN_TEST(test_the_reading_reports_a_usable_outdoor_value_only);
  RUN_TEST(test_season_mode_does_not_report_an_outdoor_value);
  RUN_TEST(test_the_gate_says_nothing_is_configured);
  RUN_TEST(test_the_gate_follows_the_season);
  RUN_TEST(test_the_gate_follows_the_outdoor_feed);
  RUN_TEST(test_a_source_wins_over_the_season_in_the_gate);
  RUN_TEST(test_the_gate_is_unknown_without_usable_climate_data);
  RUN_TEST(test_the_gate_does_not_depend_on_iaq_or_the_flag);
  RUN_TEST(test_humidify_is_not_affected);
}
