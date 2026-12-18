#pragma once

#include <cstdint>
#include <optional>

#include "e4m/product_events.hpp"

namespace e4m::units {

// Returned by the integer display helpers for NaN and infinite input.
constexpr int32_t kNoValue = INT32_MIN;

// Fahrenheit in tenths of a degree, rounded half away from zero.
int32_t celsius_to_tenths_f(float celsius);
float fahrenheit_to_celsius(float f);
float tenths_f_to_celsius(int32_t tenths_f);
// Whole Fahrenheit, rounded half away from zero.
int32_t celsius_to_whole_f(float c);

// Nearest multiple of step (1.0 or 0.5); other steps return c unchanged.
float quantize(float c, float step);
bool is_on_grid(float c, float step);

// Quantises to limits.step, then range-checks. Non-finite input gives nullopt.
std::optional<float> normalize_setpoint(float c, const Limits& limits);
// Non-finite input returns NaN so no clamped value passes validation.
float clamp_to_limits(float c, const Limits& limits);

// Tenths of the displayed unit (C or F).
int32_t display_tenths(float c, bool fahrenheit);

}  // namespace e4m::units
