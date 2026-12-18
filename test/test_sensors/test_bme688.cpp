#include <unity.h>

#include <cmath>
#include <limits>

#include "e4m/sensors/bme688.hpp"
#include "e4m/sensors/derived.hpp"
#include "e4m/sensors/scheduler.hpp"
#include "e4m/product_events.hpp"
#include "fake_clock.hpp"
#include "sensors_fake_bme688.hpp"
#include "sensors_fake_env.hpp"
#include "suites.hpp"

namespace {

using e4m::EnvReading;
using e4m::fakes::FakeBme688Backend;
using namespace e4m::sensors;

constexpr uint64_t kNow = 3000000;

Bme688Output raw_only() {
  Bme688Output o;
  o.t_raw_c = 23.4f;
  o.rh_raw_pct = 41.0f;
  o.p_pa = 100800.0f;
  o.gas_ohm = 152300.0f;
  return o;
}

Bme688Output bsec(uint8_t accuracy) {
  Bme688Output o = raw_only();
  o.t_comp_c = 22.1f;
  o.rh_comp_pct = 44.5f;
  o.iaq = 48.0f;
  o.static_iaq = 52.0f;
  o.co2eq_ppm = 520.0f;
  o.bvoc_ppm = 0.6f;
  o.gas_pct = 71.0f;
  o.iaq_accuracy = accuracy;
  return o;
}

std::optional<EnvReading> one_sample(const Bme688Output& o) {
  FakeBme688Backend be;
  Bme688Sensor s(be);
  be.push(BackendStatus::Sample, o);
  return s.poll(kNow);
}

void expect_nan(float v) { TEST_ASSERT_TRUE(std::isnan(v)); }

void test_kind_and_begin_forward_to_backend() {
  FakeBme688Backend be;
  Bme688Sensor s(be);
  TEST_ASSERT_EQUAL(e4m::SensorKind::Bme688, s.kind());
  TEST_ASSERT_TRUE(s.begin(kNow));
  TEST_ASSERT_EQUAL_INT(1, be.begin_calls);
  TEST_ASSERT_EQUAL_UINT64(kNow, be.last_begin_us);
  be.plugged = false;
  TEST_ASSERT_FALSE(s.begin(kNow + 1));
  be.due_us = 777;
  TEST_ASSERT_EQUAL_UINT64(777, s.next_due_us());
}

void test_poll_waits_for_backend_due_time() {
  FakeBme688Backend be;
  Bme688Sensor s(be);
  be.due_us = kNow + 1;
  be.push(BackendStatus::Sample, raw_only());
  TEST_ASSERT_FALSE(s.poll(kNow).has_value());
  TEST_ASSERT_FALSE(s.last_poll_failed());
  TEST_ASSERT_EQUAL_INT(0, be.run_calls);
  TEST_ASSERT_TRUE(s.poll(kNow + 1).has_value());
  TEST_ASSERT_EQUAL_INT(1, be.run_calls);
}

void test_no_data_is_neither_reading_nor_failure() {
  FakeBme688Backend be;
  Bme688Sensor s(be);
  be.push(BackendStatus::NoData);
  TEST_ASSERT_FALSE(s.poll(kNow).has_value());
  TEST_ASSERT_FALSE(s.last_poll_failed());
}

void test_failure_flag_follows_last_poll() {
  FakeBme688Backend be;
  Bme688Sensor s(be);
  be.push(BackendStatus::Failed);
  be.push(BackendStatus::Sample, raw_only());
  be.push(BackendStatus::Failed);
  be.push(BackendStatus::NoData);
  TEST_ASSERT_FALSE(s.poll(kNow).has_value());
  TEST_ASSERT_TRUE(s.last_poll_failed());
  TEST_ASSERT_TRUE(s.poll(kNow + 3000000).has_value());
  TEST_ASSERT_FALSE(s.last_poll_failed());
  s.poll(kNow + 6000000);
  TEST_ASSERT_TRUE(s.last_poll_failed());
  s.poll(kNow + 9000000);  // NoData clears it as well
  TEST_ASSERT_FALSE(s.last_poll_failed());
}

void test_raw_build_maps_measured_fields_only() {
  const auto r = one_sample(raw_only());
  TEST_ASSERT_TRUE(r.has_value());
  TEST_ASSERT_EQUAL_FLOAT(23.4f, r->t_c);
  TEST_ASSERT_EQUAL_FLOAT(41.0f, r->rh_pct);
  TEST_ASSERT_EQUAL_FLOAT(100800.0f, r->p_pa);
  TEST_ASSERT_EQUAL_FLOAT(152300.0f, r->gas_ohm);
  expect_nan(r->iaq);
  expect_nan(r->static_iaq);
  expect_nan(r->co2eq_ppm);
  expect_nan(r->bvoc_ppm);
  expect_nan(r->gas_pct);
  expect_nan(r->dew_point_c);
  TEST_ASSERT_EQUAL_UINT8(0xFF, r->iaq_accuracy);
  TEST_ASSERT_EQUAL_UINT64(kNow, r->at_us);
  TEST_ASSERT_FALSE(r->valid_climate);
  TEST_ASSERT_FALSE(r->valid_iaq);
}

void test_compensated_values_win_over_raw() {
  const auto r = one_sample(bsec(3));
  TEST_ASSERT_TRUE(r.has_value());
  TEST_ASSERT_EQUAL_FLOAT(22.1f, r->t_c);
  TEST_ASSERT_EQUAL_FLOAT(44.5f, r->rh_pct);
  TEST_ASSERT_EQUAL_FLOAT(100800.0f, r->p_pa);
}

void test_compensated_values_fall_back_to_raw_independently() {
  Bme688Output o = bsec(3);
  o.t_comp_c = e4m::kNaN;
  auto r = one_sample(o);
  TEST_ASSERT_EQUAL_FLOAT(23.4f, r->t_c);
  TEST_ASSERT_EQUAL_FLOAT(44.5f, r->rh_pct);
  o = bsec(3);
  o.rh_comp_pct = e4m::kNaN;
  r = one_sample(o);
  TEST_ASSERT_EQUAL_FLOAT(22.1f, r->t_c);
  TEST_ASSERT_EQUAL_FLOAT(41.0f, r->rh_pct);
}

struct IaqCase {
  uint8_t accuracy;
  bool published;
};

// IAQ estimates are omitted until accuracy >= 2; accuracy always passes.
void test_iaq_omitted_until_valid() {
  const IaqCase cases[] = {{0, false}, {1, false}, {2, true}, {3, true}};
  for (const IaqCase& c : cases) {
    const auto r = one_sample(bsec(c.accuracy));
    TEST_ASSERT_TRUE(r.has_value());
    TEST_ASSERT_EQUAL_UINT8(c.accuracy, r->iaq_accuracy);
    if (c.published) {
      TEST_ASSERT_EQUAL_FLOAT(48.0f, r->iaq);
      TEST_ASSERT_EQUAL_FLOAT(52.0f, r->static_iaq);
      TEST_ASSERT_EQUAL_FLOAT(520.0f, r->co2eq_ppm);
      TEST_ASSERT_EQUAL_FLOAT(0.6f, r->bvoc_ppm);
      TEST_ASSERT_EQUAL_FLOAT(71.0f, r->gas_pct);
    } else {
      expect_nan(r->iaq);
      expect_nan(r->static_iaq);
      expect_nan(r->co2eq_ppm);
      expect_nan(r->bvoc_ppm);
      expect_nan(r->gas_pct);
    }
    // Raw gas resistance is a measurement, never gated.
    TEST_ASSERT_EQUAL_FLOAT(152300.0f, r->gas_ohm);
  }
}

void test_unknown_accuracy_values_publish_nothing() {
  for (uint8_t acc : {uint8_t{4}, uint8_t{0x7F}, uint8_t{0xFF}}) {
    const auto r = one_sample(bsec(acc));
    expect_nan(r->iaq);
    expect_nan(r->co2eq_ppm);
  }
}

void test_non_finite_backend_values_become_nan() {
  const float inf = std::numeric_limits<float>::infinity();
  Bme688Output o = bsec(3);
  o.t_comp_c = inf;      // falls back to raw
  o.rh_raw_pct = -inf;   // compensated RH still wins
  o.p_pa = inf;
  o.gas_ohm = -inf;
  o.iaq = inf;
  o.co2eq_ppm = e4m::kNaN;
  const auto r = one_sample(o);
  TEST_ASSERT_EQUAL_FLOAT(23.4f, r->t_c);
  TEST_ASSERT_EQUAL_FLOAT(44.5f, r->rh_pct);
  expect_nan(r->p_pa);
  expect_nan(r->gas_ohm);
  expect_nan(r->iaq);
  expect_nan(r->co2eq_ppm);
}

void test_missing_raw_fields_stay_nan() {
  Bme688Output o;
  o.t_raw_c = 20.0f;
  const auto r = one_sample(o);
  TEST_ASSERT_TRUE(r.has_value());
  expect_nan(r->rh_pct);
  expect_nan(r->p_pa);
  expect_nan(r->gas_ohm);
}

void test_adapter_output_feeds_fill_derived() {
  auto r = one_sample(bsec(3));
  fill_derived(*r, EnvSettingsView{});
  TEST_ASSERT_TRUE(r->valid_climate);
  TEST_ASSERT_TRUE(r->valid_iaq);
  TEST_ASSERT_FALSE(std::isnan(r->dew_point_c));
  r = one_sample(bsec(1));
  fill_derived(*r, EnvSettingsView{});
  TEST_ASSERT_TRUE(r->valid_climate);
  TEST_ASSERT_FALSE(r->valid_iaq);
  r = one_sample(raw_only());
  fill_derived(*r, EnvSettingsView{});
  TEST_ASSERT_TRUE(r->valid_climate);
  TEST_ASSERT_FALSE(r->valid_iaq);
}

// The adapter feeds the same fill_derived as every other sensor: offset and
// RH compensation apply to compensated BSEC values just as to raw ones.
void test_offset_and_rh_compensation_apply_on_the_bme688_path() {
  e4m::fakes::FakeClock clock;
  e4m::fakes::RecordingSink sink(clock);
  FakeBme688Backend be;
  Bme688Sensor s(be);
  SensorScheduler sched(s, sink);
  EnvSettingsView settings;
  settings.temp_offset_c = -2.0f;
  sched.set_settings(settings);

  Bme688Output o = raw_only();  // 23.4 C / 41 % raw, no BSEC
  o.t_raw_c = 22.0f;
  o.rh_raw_pct = 40.0f;
  be.push(BackendStatus::Sample, o);
  o = bsec(3);
  o.t_comp_c = 22.0f;
  o.rh_comp_pct = 40.0f;
  be.push(BackendStatus::Sample, o);
  sched.tick(kNow);  // probe
  sched.tick(kNow);  // raw sample
  sched.tick(kNow);  // BSEC sample
  TEST_ASSERT_EQUAL_UINT32(2, sink.readings);
  for (const auto& e : sink.events) {
    if (e.is_presence) continue;
    TEST_ASSERT_EQUAL_FLOAT(20.0f, e.reading.t_c);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 45.2271f, e.reading.rh_pct);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 7.7722f, e.reading.dew_point_c);
    TEST_ASSERT_TRUE(e.reading.valid_climate);
  }
  // Same numbers as the direct fill_derived call on the adapter output.
  be.push(BackendStatus::Sample, o);
  auto direct = s.poll(kNow);
  fill_derived(*direct, settings);
  TEST_ASSERT_EQUAL_FLOAT(sink.last_reading()->reading.rh_pct, direct->rh_pct);
}

}  // namespace

void run_bme688_tests() {
  RUN_TEST(test_kind_and_begin_forward_to_backend);
  RUN_TEST(test_poll_waits_for_backend_due_time);
  RUN_TEST(test_no_data_is_neither_reading_nor_failure);
  RUN_TEST(test_failure_flag_follows_last_poll);
  RUN_TEST(test_raw_build_maps_measured_fields_only);
  RUN_TEST(test_compensated_values_win_over_raw);
  RUN_TEST(test_compensated_values_fall_back_to_raw_independently);
  RUN_TEST(test_iaq_omitted_until_valid);
  RUN_TEST(test_unknown_accuracy_values_publish_nothing);
  RUN_TEST(test_non_finite_backend_values_become_nan);
  RUN_TEST(test_missing_raw_fields_stay_nan);
  RUN_TEST(test_adapter_output_feeds_fill_derived);
  RUN_TEST(test_offset_and_rh_compensation_apply_on_the_bme688_path);
}
