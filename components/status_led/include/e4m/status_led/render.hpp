#pragma once

#include <cstdint>
#include <optional>

#include "e4m/status_led/frame.hpp"
#include "e4m/status_led/state.hpp"

namespace e4m::status_led {

struct Rendered {
  Frame frame;
  // Next time the frame may change; empty when it stays constant.
  std::optional<uint64_t> next_change_us;
};

// all_up_since_us is when AllUp was entered; unused without AllUp.
Rendered render(StateSet states, bool led_enabled, uint64_t now_us,
                uint64_t all_up_since_us);

// Stateful wrapper that records AllUp entry so its flash restarts.
class Led {
 public:
  Rendered update(StateSet states, bool led_enabled, uint64_t now_us);

 private:
  StateSet prev_;
  uint64_t all_up_since_us_ = 0;
};

}  // namespace e4m::status_led
