#include "e4m/status_led/patterns.hpp"

#include <algorithm>

namespace e4m::status_led::patterns {

bool blink_on(uint64_t phase_us, uint64_t period_us, uint64_t on_us) {
  (void)period_us;
  return phase_us < on_us;
}

bool double_blink_on(uint64_t phase_us, uint64_t period_us, uint64_t on_us) {
  (void)period_us;
  return phase_us < on_us || (phase_us >= 2 * on_us && phase_us < 3 * on_us);
}

uint8_t pulse_level(uint64_t phase_us, uint64_t period_us) {
  const uint64_t half = period_us / 2;
  if (phase_us < half) {
    return static_cast<uint8_t>(phase_us * 255 / half);
  }
  return static_cast<uint8_t>((period_us - phase_us) * 255 /
                              (period_us - half));
}

Frame scale(Frame color, uint8_t pct, uint8_t level) {
  const uint32_t k = std::min<uint32_t>(pct, 100) * level;
  const auto ch = [k](uint8_t c) {
    return static_cast<uint8_t>(c * k / (100u * 255u));
  };
  return Frame{ch(color.r), ch(color.g), ch(color.b)};
}

}  // namespace e4m::status_led::patterns
