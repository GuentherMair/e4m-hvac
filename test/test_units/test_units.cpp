#include <unity.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

#include "e4m/product_events.hpp"
#include "e4m/units/convert.hpp"

using namespace e4m;
using namespace e4m::units;

void setUp() {}
void tearDown() {}

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();

Limits limits(float step) {
  Limits l;
  l.min_c = 16;
  l.max_c = 31;
  l.step = step;
  return l;
}

// Whole-degree and half-degree grids from 16 to 31 C, as exact floats.
template <typename F>
void for_grid(float step, F f) {
  const int n = static_cast<int>(15.0f / step) + 1;
  for (int i = 0; i < n; ++i) f(16.0f + static_cast<float>(i) * step);
}

}  // namespace

// ---- existing behaviour -------------------------------------------------

struct Case {
  float c;
  int32_t tenths_f;
};

void test_known_points() {
  const Case cases[] = {
      {0.0f, 320}, {100.0f, 2120}, {-40.0f, -400}, {20.0f, 680}, {21.5f, 707},
  };
  for (const Case& k : cases) {
    TEST_ASSERT_EQUAL_INT32(k.tenths_f, celsius_to_tenths_f(k.c));
  }
}

// Exact binary inputs whose result lands on x.5 tenths.
void test_half_rounds_away_from_zero() {
  TEST_ASSERT_EQUAL_INT32(325, celsius_to_tenths_f(0.25f));
  TEST_ASSERT_EQUAL_INT32(316, celsius_to_tenths_f(-0.25f));
  TEST_ASSERT_EQUAL_INT32(-405, celsius_to_tenths_f(-40.25f));
}

void test_inexact_input_rounds_to_nearest() {
  TEST_ASSERT_EQUAL_INT32(979, celsius_to_tenths_f(36.6f));
  TEST_ASSERT_EQUAL_INT32(321, celsius_to_tenths_f(0.05f));
}

// ---- conversions --------------------------------------------------------

void test_fahrenheit_to_celsius_points() {
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.0f, fahrenheit_to_celsius(32.0f));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 100.0f, fahrenheit_to_celsius(212.0f));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, -40.0f, fahrenheit_to_celsius(-40.0f));
  TEST_ASSERT_FLOAT_WITHIN(1e-3f, 17.7778f, fahrenheit_to_celsius(64.0f));
}

void test_tenths_f_to_celsius_points() {
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 0.0f, tenths_f_to_celsius(320));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 100.0f, tenths_f_to_celsius(2120));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, -40.0f, tenths_f_to_celsius(-400));
  TEST_ASSERT_FLOAT_WITHIN(1e-4f, 22.5f, tenths_f_to_celsius(725));
}

void test_celsius_to_whole_f_points() {
  TEST_ASSERT_EQUAL_INT32(32, celsius_to_whole_f(0.0f));
  TEST_ASSERT_EQUAL_INT32(212, celsius_to_whole_f(100.0f));
  TEST_ASSERT_EQUAL_INT32(-40, celsius_to_whole_f(-40.0f));
  TEST_ASSERT_EQUAL_INT32(64, celsius_to_whole_f(17.8f));  // 64.04
  TEST_ASSERT_EQUAL_INT32(73, celsius_to_whole_f(22.5f));  // 72.5 up
}

// Half away from zero: 0.5 F ties go away from zero on both signs.
void test_celsius_to_whole_f_half_away_from_zero() {
  // -17.5 C = 0.5 F exactly, -17.5 -> 1 F
  TEST_ASSERT_EQUAL_INT32(1, celsius_to_whole_f(-17.5f));
  // -17.7777 C = 0.0002 F -> 0 (no tie, just the small side)
  TEST_ASSERT_EQUAL_INT32(0, celsius_to_whole_f(-17.7777f));
  // 0.25 C = 32.45 F -> 32
  TEST_ASSERT_EQUAL_INT32(32, celsius_to_whole_f(0.25f));
}

void test_non_finite_conversions_do_not_crash() {
  const float bad[] = {std::numeric_limits<float>::quiet_NaN(), kInf, -kInf};
  for (float v : bad) {
    (void)fahrenheit_to_celsius(v);
    (void)celsius_to_whole_f(v);
    (void)celsius_to_tenths_f(v);
    (void)display_tenths(v, true);
    (void)display_tenths(v, false);
  }
  TEST_ASSERT_TRUE(std::isnan(fahrenheit_to_celsius(kNaN)));
  TEST_ASSERT_TRUE(std::isinf(fahrenheit_to_celsius(kInf)));
}

// ---- quantize -----------------------------------------------------------

void test_quantize_whole_degrees() {
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 18.0f, quantize(18.4f, 1.0f));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 19.0f, quantize(18.5f, 1.0f));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, -19.0f, quantize(-18.5f, 1.0f));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, -18.0f, quantize(-18.4f, 1.0f));
}

void test_quantize_half_degrees() {
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 18.5f, quantize(18.4f, 0.5f));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 18.5f, quantize(18.25f, 0.5f));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 18.0f, quantize(18.2f, 0.5f));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, -0.5f, quantize(-0.25f, 0.5f));
}

void test_quantize_invalid_step_returns_input() {
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 18.3f, quantize(18.3f, 0.25f));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 18.3f, quantize(18.3f, 0.0f));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 18.3f, quantize(18.3f, -1.0f));
}

void test_quantize_non_finite_passes_through() {
  TEST_ASSERT_TRUE(std::isnan(quantize(kNaN, 1.0f)));
  TEST_ASSERT_TRUE(std::isinf(quantize(kInf, 0.5f)));
}

void test_is_on_grid() {
  TEST_ASSERT_TRUE(is_on_grid(18.5f, 0.5f));
  TEST_ASSERT_TRUE(is_on_grid(18.0f, 1.0f));
  TEST_ASSERT_FALSE(is_on_grid(18.5f, 1.0f));
  TEST_ASSERT_FALSE(is_on_grid(18.3f, 0.5f));
  TEST_ASSERT_FALSE(is_on_grid(18.0f, 0.25f));
  TEST_ASSERT_FALSE(is_on_grid(kNaN, 1.0f));
  TEST_ASSERT_FALSE(is_on_grid(kInf, 0.5f));
}

// ---- normalize_setpoint -------------------------------------------------

void test_normalize_whole_degree_boundaries() {
  const Limits l = limits(1.0f);
  TEST_ASSERT_FALSE(normalize_setpoint(15.0f, l).has_value());  // min-1
  TEST_ASSERT_FALSE(normalize_setpoint(15.4f, l).has_value());  // rounds to 15
  auto lo = normalize_setpoint(16.0f, l);  // min
  TEST_ASSERT_TRUE(lo.has_value());
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 16.0f, *lo);
  auto hi = normalize_setpoint(31.0f, l);  // max
  TEST_ASSERT_TRUE(hi.has_value());
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 31.0f, *hi);
  TEST_ASSERT_FALSE(normalize_setpoint(31.5f, l).has_value());  // rounds to 32
  TEST_ASSERT_FALSE(normalize_setpoint(32.0f, l).has_value());  // max+1
}

// The range check happens after quantising: 15.5 rounds up into range.
void test_normalize_range_checked_after_quantising() {
  const auto v = normalize_setpoint(15.5f, limits(1.0f));
  TEST_ASSERT_TRUE(v.has_value());
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 16.0f, *v);
}

void test_normalize_half_degree_grid() {
  const Limits l = limits(0.5f);
  auto v = normalize_setpoint(22.3f, l);  // -> 22.5
  TEST_ASSERT_TRUE(v.has_value());
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 22.5f, *v);
  TEST_ASSERT_FALSE(normalize_setpoint(15.7f, l).has_value());  // -> 15.5
  TEST_ASSERT_TRUE(normalize_setpoint(15.75f, l).has_value());  // -> 16
  TEST_ASSERT_FALSE(normalize_setpoint(31.3f, l).has_value());  // -> 31.5
}

void test_normalize_custom_limits() {
  Limits l = limits(1.0f);
  l.min_c = 18;
  l.max_c = 25;
  TEST_ASSERT_FALSE(normalize_setpoint(17.0f, l).has_value());
  TEST_ASSERT_TRUE(normalize_setpoint(18.0f, l).has_value());
  TEST_ASSERT_TRUE(normalize_setpoint(25.0f, l).has_value());
  TEST_ASSERT_FALSE(normalize_setpoint(26.0f, l).has_value());
}

void test_normalize_rejects_non_finite_and_bad_step() {
  const Limits l = limits(1.0f);
  TEST_ASSERT_FALSE(normalize_setpoint(kNaN, l).has_value());
  TEST_ASSERT_FALSE(normalize_setpoint(kInf, l).has_value());
  TEST_ASSERT_FALSE(normalize_setpoint(-kInf, l).has_value());
  TEST_ASSERT_FALSE(normalize_setpoint(22.0f, limits(0.25f)).has_value());
}

void test_normalize_grid_values_survive() {
  const float steps[] = {1.0f, 0.5f};
  for (float step : steps) {
    const Limits l = limits(step);
    for_grid(step, [&](float c) {
      const auto v = normalize_setpoint(c, l);
      TEST_ASSERT_TRUE(v.has_value());
      TEST_ASSERT_FLOAT_WITHIN(1e-6f, c, *v);
    });
  }
}

// ---- clamp and display --------------------------------------------------

void test_clamp_to_limits() {
  const Limits l = limits(1.0f);
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 16.0f, clamp_to_limits(10.0f, l));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 31.0f, clamp_to_limits(40.0f, l));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 22.5f, clamp_to_limits(22.5f, l));
  TEST_ASSERT_TRUE(std::isnan(clamp_to_limits(kNaN, l)));
  // Infinity must not turn into a valid setpoint.
  TEST_ASSERT_TRUE(std::isnan(clamp_to_limits(kInf, l)));
  TEST_ASSERT_FALSE(normalize_setpoint(clamp_to_limits(kInf, l), l).has_value());
}

void test_display_tenths_celsius_and_fahrenheit() {
  TEST_ASSERT_EQUAL_INT32(225, display_tenths(22.5f, false));
  TEST_ASSERT_EQUAL_INT32(-3, display_tenths(-0.25f, false));  // half away
  TEST_ASSERT_EQUAL_INT32(725, display_tenths(22.5f, true));
  TEST_ASSERT_EQUAL_INT32(316, display_tenths(-0.25f, true));
}

// ---- invariants over the setpoint grid ----------------------------------

// Tenths of F at 0.5 C resolution must come back to the same setpoint.
void test_invariant_tenths_round_trip_half_grid() {
  for_grid(0.5f, [](float c) {
    const float back =
        quantize(tenths_f_to_celsius(celsius_to_tenths_f(c)), 0.5f);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, c, back);
  });
}

// Whole F at 1 C resolution must come back to the same setpoint.
void test_invariant_whole_f_round_trip_whole_grid() {
  for_grid(1.0f, [](float c) {
    const float back =
        quantize(fahrenheit_to_celsius(static_cast<float>(
                     celsius_to_whole_f(c))), 1.0f);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, c, back);
  });
}

// Regression for the legacy truncation defect (docs/issues.md H-08).
void test_regression_legacy_fahrenheit_setpoints_survive() {
  const float legacy_bad[] = {18.0f, 19.0f, 23.0f, 24.0f, 28.0f, 29.0f};
  for (float c : legacy_bad) {
    const float f = static_cast<float>(celsius_to_whole_f(c));
    const float back = quantize(fahrenheit_to_celsius(f), 1.0f);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, c, back);
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_known_points);
  RUN_TEST(test_half_rounds_away_from_zero);
  RUN_TEST(test_inexact_input_rounds_to_nearest);
  RUN_TEST(test_fahrenheit_to_celsius_points);
  RUN_TEST(test_tenths_f_to_celsius_points);
  RUN_TEST(test_celsius_to_whole_f_points);
  RUN_TEST(test_celsius_to_whole_f_half_away_from_zero);
  RUN_TEST(test_non_finite_conversions_do_not_crash);
  RUN_TEST(test_quantize_whole_degrees);
  RUN_TEST(test_quantize_half_degrees);
  RUN_TEST(test_quantize_invalid_step_returns_input);
  RUN_TEST(test_quantize_non_finite_passes_through);
  RUN_TEST(test_is_on_grid);
  RUN_TEST(test_normalize_whole_degree_boundaries);
  RUN_TEST(test_normalize_range_checked_after_quantising);
  RUN_TEST(test_normalize_half_degree_grid);
  RUN_TEST(test_normalize_custom_limits);
  RUN_TEST(test_normalize_rejects_non_finite_and_bad_step);
  RUN_TEST(test_normalize_grid_values_survive);
  RUN_TEST(test_clamp_to_limits);
  RUN_TEST(test_display_tenths_celsius_and_fahrenheit);
  RUN_TEST(test_invariant_tenths_round_trip_half_grid);
  RUN_TEST(test_invariant_whole_f_round_trip_whole_grid);
  RUN_TEST(test_regression_legacy_fahrenheit_setpoints_survive);
  return UNITY_END();
}
