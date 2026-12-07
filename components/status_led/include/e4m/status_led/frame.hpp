#pragma once

#include <cstdint>

namespace e4m::status_led {

struct Frame {
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
};

inline constexpr bool operator==(Frame a, Frame b) {
  return a.r == b.r && a.g == b.g && a.b == b.b;
}

}  // namespace e4m::status_led
