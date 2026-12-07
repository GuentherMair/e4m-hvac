#pragma once

#include <cstdint>

#include "e4m/status_led/frame.hpp"

namespace e4m::status_led::patterns {

// Phases and periods are in microseconds, with on_us < period_us.
bool blink_on(uint64_t phase_us, uint64_t period_us, uint64_t on_us);
// Two short pulses per period, at [0, on) and [2 on, 3 on).
bool double_blink_on(uint64_t phase_us, uint64_t period_us, uint64_t on_us);
// Triangle over one period: 0 at phase 0, 255 at half period.
uint8_t pulse_level(uint64_t phase_us, uint64_t period_us);
// Colour scaled by level (0..255) and brightness pct (0..100).
Frame scale(Frame color, uint8_t pct, uint8_t level);

}  // namespace e4m::status_led::patterns
