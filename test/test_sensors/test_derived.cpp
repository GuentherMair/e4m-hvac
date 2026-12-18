#include <unity.h>

#include <cmath>
#include <limits>

#include "e4m/sensors/derived.hpp"
#include "e4m/product_events.hpp"
#include "suites.hpp"

namespace {

using namespace e4m;
using namespace e4m::sensors;

constexpr float kInf = std::numeric_limits<float>::infinity();

struct Golden {
  float t, rh, dew, abs_h;
};

// Reference values from the spec formulas (Magnus 17.62 / 243.12, 216.7).
const Golden kGolden[] = {
    {20.0f, 50.0f, 9.2552f, 8.6214f},   {0.0f, 50.0f, -9.2020f, 2.4244f},
    {0.0f, 100.0f, 0.0f, 4.8489f},      {35.0f, 90.0f, 33.1105f, 35.5240f},
    {25.0f, 60.0f, 16.6931f, 13.7807f}, {-45.0f, 1.0f, -79.7873f, 0.0011f},
    {60.0f, 100.0f, 60.0f, 130.0479f},  {60.0f, 1.0f, -14.4989f, 1.3005f},
    {10.0f, 10.0f, -20.3140f, 0.9383f},
};

void test_golden_values() {
  for (const Golden& g : kGolden) {
    TEST_ASSERT_FLOAT_WITHIN(0.01f, g.dew, dew_point_c(g.t, g.rh));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, g.abs_h, abs_humidity_gm3(g.t, g.rh));
  }
}

// Spec text: 9.26 C and 8.64 g/m3. The 8.64 does not follow from the spec's
// own formula (8.62); accept the quoted figure within 0.03.
void test_spec_quoted_golden_20c_50pct() {
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 9.26f, dew_point_c(20.0f, 50.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.03f, 8.64f, abs_humidity_gm3(20.0f, 50.0f));
}

void test_dew_point_never_above_temperature() {
  for (float t = -45.0f; t <= 60.0f; t += 5.0f) {
    for (float rh = 1.0f; rh <= 100.0f; rh += 9.0f) {
      TEST_ASSERT_TRUE(dew_point_c(t, rh) <= t + 0.001f);
    }
  }
}

void test_dew_point_monotonic_in_rh_and_t() {
  float prev = -1000.0f;
  for (float rh = 1.0f; rh <= 100.0f; rh += 1.0f) {
    const float d = dew_point_c(22.0f, rh);
    TEST_ASSERT_TRUE(d > prev);
    prev = d;
  }
  prev = -1000.0f;
  for (float t = -45.0f; t <= 60.0f; t += 1.0f) {
    const float d = dew_point_c(t, 50.0f);
    TEST_ASSERT_TRUE(d > prev);
    prev = d;
  }
}

struct Edge {
  float t, rh;
  bool valid;
};

void test_range_edges() {
  const Edge cases[] = {
      {-45.0f, 50.0f, true},           {-45.01f, 50.0f, false},
      {-44.99f, 50.0f, true},          {60.0f, 50.0f, true},
      {60.01f, 50.0f, false},          {59.99f, 50.0f, true},
      {20.0f, 1.0f, true},             {20.0f, 0.99f, false},
      {20.0f, 0.0f, false},            {20.0f, 100.0f, true},
      {20.0f, 100.01f, false},         {20.0f, -5.0f, false},
      {kNaN, 50.0f, false},            {20.0f, kNaN, false},
      {kInf, 50.0f, false},            {-kInf, 50.0f, false},
      {20.0f, kInf, false},            {kNaN, kNaN, false},
  };
  for (const Edge& e : cases) {
    TEST_ASSERT_EQUAL_INT(e.valid, std::isfinite(dew_point_c(e.t, e.rh)));
    TEST_ASSERT_EQUAL_INT(e.valid, std::isfinite(abs_humidity_gm3(e.t, e.rh)));
  }
}

struct SeaCase {
  float p, h, expect;
};

void test_sea_level_pressure() {
  // Station pressures from the standard atmosphere map back to 101325 Pa.
  const SeaCase cases[] = {
      {101325.0f, 0.0f, 101325.0f}, {100130.0f, 100.0f, 101325.0f},
      {95462.0f, 500.0f, 101325.0f}, {89876.0f, 1000.0f, 101325.0f},
      {102532.0f, -100.0f, 101325.0f}, {54000.0f, 5000.0f, 101278.0f},
      {100000.0f, -500.0f, 94276.0f},
  };
  for (const SeaCase& c : cases) {
    TEST_ASSERT_FLOAT_WITHIN(2.0f, c.expect, sea_level_pressure_pa(c.p, c.h));
  }
}

void test_sea_level_pressure_rejects_bad_input() {
  TEST_ASSERT_TRUE(std::isnan(sea_level_pressure_pa(kNaN, 100.0f)));
  TEST_ASSERT_TRUE(std::isnan(sea_level_pressure_pa(100000.0f, kNaN)));
  TEST_ASSERT_TRUE(std::isnan(sea_level_pressure_pa(kInf, 100.0f)));
  TEST_ASSERT_TRUE(std::isnan(sea_level_pressure_pa(0.0f, 100.0f)));
  TEST_ASSERT_TRUE(std::isnan(sea_level_pressure_pa(-5.0f, 100.0f)));
  TEST_ASSERT_TRUE(std::isnan(sea_level_pressure_pa(100000.0f, -500.1f)));
  TEST_ASSERT_TRUE(std::isnan(sea_level_pressure_pa(100000.0f, 5000.1f)));
  TEST_ASSERT_TRUE(std::isfinite(sea_level_pressure_pa(100000.0f, -500.0f)));
  TEST_ASSERT_TRUE(std::isfinite(sea_level_pressure_pa(100000.0f, 5000.0f)));
}

void test_temp_offset() {
  TEST_ASSERT_EQUAL_FLOAT(21.5f, apply_temp_offset(23.0f, -1.5f));
  TEST_ASSERT_EQUAL_FLOAT(23.0f, apply_temp_offset(23.0f, 0.0f));
  TEST_ASSERT_EQUAL_FLOAT(33.0f, apply_temp_offset(23.0f, 10.0f));
  TEST_ASSERT_EQUAL_FLOAT(13.0f, apply_temp_offset(23.0f, -10.0f));
  // Out of the setting range: clamped, never amplified.
  TEST_ASSERT_EQUAL_FLOAT(33.0f, apply_temp_offset(23.0f, 10.5f));
  TEST_ASSERT_EQUAL_FLOAT(13.0f, apply_temp_offset(23.0f, -1e30f));
  TEST_ASSERT_EQUAL_FLOAT(23.0f, apply_temp_offset(23.0f, kNaN));
  TEST_ASSERT_EQUAL_FLOAT(23.0f, apply_temp_offset(23.0f, kInf));
  TEST_ASSERT_TRUE(std::isnan(apply_temp_offset(kNaN, 1.0f)));
}

EnvReading climate(float t, float rh, float p) {
  EnvReading r;
  r.t_c = t;
  r.rh_pct = rh;
  r.p_pa = p;
  r.at_us = 123456;
  return r;
}

void test_fill_derived_basic() {
  EnvReading r = climate(20.0f, 50.0f, 101325.0f);
  fill_derived(r, EnvSettingsView{});
  TEST_ASSERT_EQUAL_FLOAT(20.0f, r.t_c);
  TEST_ASSERT_EQUAL_FLOAT(50.0f, r.rh_pct);
  TEST_ASSERT_EQUAL_FLOAT(101325.0f, r.p_pa);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 9.2552f, r.dew_point_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 8.6214f, r.abs_humidity_gm3);
  TEST_ASSERT_TRUE(r.valid_climate);
  TEST_ASSERT_FALSE(r.valid_iaq);
  TEST_ASSERT_EQUAL_UINT64(123456, r.at_us);
}

void test_fill_derived_offset_feeds_derived_values() {
  EnvReading r = climate(23.0f, 50.0f, 101325.0f);
  EnvSettingsView s;
  s.temp_offset_c = -3.0f;
  fill_derived(r, s);
  // Ambient 20 C; RH follows the vapour pressure: 50 % * es(23) / es(20).
  TEST_ASSERT_EQUAL_FLOAT(20.0f, r.t_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 60.0728f, r.rh_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 12.0139f, r.dew_point_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.3582f, r.abs_humidity_gm3);
}

struct RhCase {
  float t, rh, offset;
  float ambient_t, ambient_rh;
};

void test_rh_is_compensated_for_the_offset() {
  const RhCase cases[] = {
      {22.0f, 40.0f, -2.0f, 20.0f, 45.2271f},  // sensor 2 C too warm
      {20.0f, 50.0f, 2.0f, 22.0f, 44.2213f},   // sensor 2 C too cold
      {23.0f, 50.0f, -1.5f, 21.5f, 54.7770f},
      {30.0f, 50.0f, 2.0f, 32.0f, 44.6120f},
      {0.0f, 50.0f, -5.0f, -5.0f, 72.3854f},
      {-10.0f, 70.0f, 3.0f, -7.0f, 55.4246f},
  };
  for (const RhCase& c : cases) {
    EnvReading r = climate(c.t, c.rh, 101325.0f);
    EnvSettingsView s;
    s.temp_offset_c = c.offset;
    fill_derived(r, s);
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, c.ambient_t, r.t_c);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, c.ambient_rh, r.rh_pct);
  }
}

void test_rh_example_from_brief() {
  EnvReading r = climate(22.0f, 40.0f, 101325.0f);
  EnvSettingsView s;
  s.temp_offset_c = -2.0f;
  fill_derived(r, s);
  TEST_ASSERT_EQUAL_FLOAT(20.0f, r.t_c);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 45.4f, r.rh_pct);
}

void test_rh_compensation_clamps_at_100() {
  // 25 C / 90 % measured, ambient 15 C: 166 % would be supersaturated.
  EnvReading r = climate(25.0f, 90.0f, 101325.0f);
  EnvSettingsView s;
  s.temp_offset_c = -10.0f;
  fill_derived(r, s);
  TEST_ASSERT_EQUAL_FLOAT(15.0f, r.t_c);
  TEST_ASSERT_EQUAL_FLOAT(100.0f, r.rh_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 15.0f, r.dew_point_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 12.7972f, r.abs_humidity_gm3);
  TEST_ASSERT_TRUE(r.valid_climate);  // raw values were in range
}

void test_rh_zero_offset_is_bit_identical() {
  const float values[] = {0.0f, 0.1f, 33.333333f, 49.999996f, 100.0f};
  const float zeros[] = {0.0f, -0.0f};
  for (float rh : values) {
    for (float z : zeros) {
      EnvReading r = climate(21.7f, rh, 101325.0f);
      EnvSettingsView s;
      s.temp_offset_c = z;
      fill_derived(r, s);
      TEST_ASSERT_EQUAL_MEMORY(&rh, &r.rh_pct, sizeof rh);
      const float t = 21.7f;
      TEST_ASSERT_EQUAL_MEMORY(&t, &r.t_c, sizeof t);
    }
  }
  // A non-finite offset counts as zero.
  EnvReading r = climate(21.7f, 33.333333f, 101325.0f);
  EnvSettingsView s;
  s.temp_offset_c = kNaN;
  fill_derived(r, s);
  TEST_ASSERT_EQUAL_FLOAT(33.333333f, r.rh_pct);
}

void test_rh_compensation_edge_inputs() {
  EnvSettingsView s;
  s.temp_offset_c = -2.0f;
  EnvReading r = climate(22.0f, kNaN, 101325.0f);
  fill_derived(r, s);
  TEST_ASSERT_TRUE(std::isnan(r.rh_pct));
  r = climate(22.0f, 0.0f, 101325.0f);
  fill_derived(r, s);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, r.rh_pct);
  // Unusable temperatures never produce a number out of thin air.
  for (float t : {kNaN, kInf, -kInf, -300.0f, -243.12f, 1e30f}) {
    r = climate(t, 40.0f, 101325.0f);
    fill_derived(r, s);
    TEST_ASSERT_FALSE(r.valid_climate);
    TEST_ASSERT_TRUE(std::isnan(r.rh_pct) ||
                     (r.rh_pct >= 0.0f && r.rh_pct <= 100.0f));
  }
}

void test_rh_compensation_uses_clamped_offset() {
  EnvReading a = climate(25.0f, 40.0f, 101325.0f);
  EnvReading b = a;
  EnvSettingsView s;
  s.temp_offset_c = -50.0f;
  fill_derived(a, s);
  s.temp_offset_c = -10.0f;
  fill_derived(b, s);
  TEST_ASSERT_EQUAL_FLOAT(b.t_c, a.t_c);
  TEST_ASSERT_EQUAL_FLOAT(b.rh_pct, a.rh_pct);
}

// The dew point of the air does not depend on sensor self-heating.
void test_dew_point_is_invariant_under_offset() {
  struct Tri {
    float t, rh, offset;
  };
  const Tri tris[] = {
      {22.0f, 40.0f, -2.0f}, {20.0f, 50.0f, 2.0f},  {25.0f, 60.0f, -3.0f},
      {30.0f, 50.0f, 2.0f},  {35.0f, 30.0f, 5.0f},  {0.0f, 50.0f, -5.0f},
      {-10.0f, 70.0f, 3.0f}, {23.0f, 50.0f, -1.5f}, {45.0f, 20.0f, -8.0f},
      {15.0f, 85.0f, 4.0f},  {5.0f, 95.0f, 10.0f},  {28.0f, 35.0f, -10.0f},
  };
  for (const Tri& t : tris) {
    const float measured = dew_point_c(t.t, t.rh);
    EnvReading r = climate(t.t, t.rh, 101325.0f);
    EnvSettingsView s;
    s.temp_offset_c = t.offset;
    fill_derived(r, s);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, measured, r.dew_point_c);
    // Same vapour pressure, so only the air density term differs.
    TEST_ASSERT_FLOAT_WITHIN(
        0.01f, abs_humidity_gm3(t.t, t.rh) * (273.15f + t.t) /
                   (273.15f + t.t + t.offset),
        r.abs_humidity_gm3);
  }
}

void test_fill_derived_validity_uses_raw_value_not_offset() {
  // 90 C raw is outside the sensor range even if the offset brings it down.
  EnvReading r = climate(90.0f, 50.0f, 101325.0f);
  EnvSettingsView s;
  s.temp_offset_c = -10.0f;
  fill_derived(r, s);
  TEST_ASSERT_FALSE(r.valid_climate);
  // 85 C raw is the edge; with +10 the corrected value is 95 but still valid.
  r = climate(85.0f, 50.0f, 101325.0f);
  s.temp_offset_c = 10.0f;
  fill_derived(r, s);
  TEST_ASSERT_TRUE(r.valid_climate);
  TEST_ASSERT_EQUAL_FLOAT(95.0f, r.t_c);
  TEST_ASSERT_TRUE(std::isnan(r.dew_point_c));
}

struct ClimateCase {
  float t, rh, p;
  bool valid;
};

void test_fill_derived_climate_range_edges() {
  const ClimateCase cases[] = {
      {-40.0f, 50.0f, 101325.0f, true},   {-40.01f, 50.0f, 101325.0f, false},
      {85.0f, 50.0f, 101325.0f, true},    {85.01f, 50.0f, 101325.0f, false},
      {20.0f, 0.0f, 101325.0f, true},     {20.0f, -0.01f, 101325.0f, false},
      {20.0f, 100.0f, 101325.0f, true},   {20.0f, 100.01f, 101325.0f, false},
      {20.0f, 50.0f, 30000.0f, true},     {20.0f, 50.0f, 29999.0f, false},
      {20.0f, 50.0f, 110000.0f, true},    {20.0f, 50.0f, 110001.0f, false},
      {kNaN, 50.0f, 101325.0f, false},    {20.0f, kNaN, 101325.0f, false},
      {20.0f, 50.0f, kNaN, false},        {20.0f, 50.0f, kInf, false},
  };
  for (const ClimateCase& c : cases) {
    EnvReading r = climate(c.t, c.rh, c.p);
    fill_derived(r, EnvSettingsView{});
    TEST_ASSERT_EQUAL_INT(c.valid, r.valid_climate);
  }
}

void test_fill_derived_partial_sensor_fields_stay_nan() {
  // BMP280-only: no RH, so no humidity-derived values and no valid climate.
  EnvReading r = climate(20.0f, kNaN, 101325.0f);
  fill_derived(r, EnvSettingsView{});
  TEST_ASSERT_TRUE(std::isnan(r.rh_pct));
  TEST_ASSERT_TRUE(std::isnan(r.dew_point_c));
  TEST_ASSERT_TRUE(std::isnan(r.abs_humidity_gm3));
  TEST_ASSERT_FALSE(r.valid_climate);
  TEST_ASSERT_EQUAL_FLOAT(20.0f, r.t_c);
  TEST_ASSERT_EQUAL_FLOAT(101325.0f, r.p_pa);
}

void test_fill_derived_all_nan_stays_nan() {
  EnvReading r;
  fill_derived(r, EnvSettingsView{});
  TEST_ASSERT_TRUE(std::isnan(r.t_c));
  TEST_ASSERT_TRUE(std::isnan(r.dew_point_c));
  TEST_ASSERT_FALSE(r.valid_climate);
  TEST_ASSERT_FALSE(r.valid_iaq);
}

struct IaqCase {
  uint8_t accuracy;
  float iaq;
  bool valid;
};

void test_fill_derived_valid_iaq() {
  const IaqCase cases[] = {
      {0, 50.0f, false}, {1, 50.0f, false}, {2, 50.0f, true},
      {3, 50.0f, true},  {0xFF, 50.0f, false}, {4, 50.0f, false},
      {3, kNaN, false},  {2, kNaN, false},
  };
  for (const IaqCase& c : cases) {
    EnvReading r = climate(20.0f, 50.0f, 101325.0f);
    r.iaq = c.iaq;
    r.iaq_accuracy = c.accuracy;
    fill_derived(r, EnvSettingsView{});
    TEST_ASSERT_EQUAL_INT(c.valid, r.valid_iaq);
  }
}

void test_fill_derived_leaves_bsec_fields_alone() {
  EnvReading r = climate(20.0f, 50.0f, 101325.0f);
  r.iaq = 48.0f;
  r.static_iaq = 52.0f;
  r.co2eq_ppm = 520.0f;
  r.bvoc_ppm = 0.6f;
  r.gas_pct = 71.0f;
  r.gas_ohm = 152300.0f;
  r.iaq_accuracy = 3;
  fill_derived(r, EnvSettingsView{});
  TEST_ASSERT_EQUAL_FLOAT(48.0f, r.iaq);
  TEST_ASSERT_EQUAL_FLOAT(52.0f, r.static_iaq);
  TEST_ASSERT_EQUAL_FLOAT(520.0f, r.co2eq_ppm);
  TEST_ASSERT_EQUAL_FLOAT(0.6f, r.bvoc_ppm);
  TEST_ASSERT_EQUAL_FLOAT(71.0f, r.gas_pct);
  TEST_ASSERT_EQUAL_FLOAT(152300.0f, r.gas_ohm);
  TEST_ASSERT_EQUAL_UINT8(3, r.iaq_accuracy);
}

}  // namespace

void run_derived_tests() {
  RUN_TEST(test_golden_values);
  RUN_TEST(test_spec_quoted_golden_20c_50pct);
  RUN_TEST(test_dew_point_never_above_temperature);
  RUN_TEST(test_dew_point_monotonic_in_rh_and_t);
  RUN_TEST(test_range_edges);
  RUN_TEST(test_sea_level_pressure);
  RUN_TEST(test_sea_level_pressure_rejects_bad_input);
  RUN_TEST(test_temp_offset);
  RUN_TEST(test_fill_derived_basic);
  RUN_TEST(test_fill_derived_offset_feeds_derived_values);
  RUN_TEST(test_rh_is_compensated_for_the_offset);
  RUN_TEST(test_rh_example_from_brief);
  RUN_TEST(test_rh_compensation_clamps_at_100);
  RUN_TEST(test_rh_zero_offset_is_bit_identical);
  RUN_TEST(test_rh_compensation_edge_inputs);
  RUN_TEST(test_rh_compensation_uses_clamped_offset);
  RUN_TEST(test_dew_point_is_invariant_under_offset);
  RUN_TEST(test_fill_derived_validity_uses_raw_value_not_offset);
  RUN_TEST(test_fill_derived_climate_range_edges);
  RUN_TEST(test_fill_derived_partial_sensor_fields_stay_nan);
  RUN_TEST(test_fill_derived_all_nan_stays_nan);
  RUN_TEST(test_fill_derived_valid_iaq);
  RUN_TEST(test_fill_derived_leaves_bsec_fields_alone);
}
