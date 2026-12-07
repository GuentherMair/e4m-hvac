#include "e4m/units/convert.hpp"

#include <cmath>
#include <cstdint>

namespace e4m::units {
namespace {

// Saturates out-of-range values; NaN and inf have no integer value.
int32_t round_to_i32(double x) {
  if (!std::isfinite(x)) return kNoValue;
  const double r = std::round(x);
  if (r >= 2147483647.0) return INT32_MAX;
  if (r <= -2147483648.0) return INT32_MIN;
  return static_cast<int32_t>(r);
}

bool valid_step(float step) { return step == 1.0f || step == 0.5f; }

}  // namespace

int32_t celsius_to_tenths_f(float celsius) {
  // 10 * (c * 9/5 + 32) as one affine step keeps x.5 cases exact.
  return round_to_i32(static_cast<double>(celsius) * 18.0 + 320.0);
}

float fahrenheit_to_celsius(float f) {
  return static_cast<float>((static_cast<double>(f) - 32.0) * 5.0 / 9.0);
}

float tenths_f_to_celsius(int32_t tenths_f) {
  return static_cast<float>((static_cast<double>(tenths_f) - 320.0) / 18.0);
}

int32_t celsius_to_whole_f(float c) {
  return round_to_i32(static_cast<double>(c) * 9.0 / 5.0 + 32.0);
}

float quantize(float c, float step) {
  if (!valid_step(step) || !std::isfinite(c)) return c;
  const double q = std::round(static_cast<double>(c) / step) * step;
  // Adding +0.0 turns a negative zero into +0.0.
  return static_cast<float>(q) + 0.0f;
}

bool is_on_grid(float c, float step) {
  return valid_step(step) && std::isfinite(c) && quantize(c, step) == c;
}

std::optional<float> normalize_setpoint(float c, const Limits& limits) {
  if (!std::isfinite(c) || !valid_step(limits.step)) return std::nullopt;
  const float q = quantize(c, limits.step);
  if (q < static_cast<float>(limits.min_c) ||
      q > static_cast<float>(limits.max_c)) {
    return std::nullopt;
  }
  return q;
}

float clamp_to_limits(float c, const Limits& limits) {
  if (!std::isfinite(c)) return kNaN;
  const float lo = static_cast<float>(limits.min_c);
  const float hi = static_cast<float>(limits.max_c);
  if (c < lo) return lo;
  if (c > hi) return hi;
  return c;
}

int32_t display_tenths(float c, bool fahrenheit) {
  if (fahrenheit) return celsius_to_tenths_f(c);
  return round_to_i32(static_cast<double>(c) * 10.0);
}

}  // namespace e4m::units
