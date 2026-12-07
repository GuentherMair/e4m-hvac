#pragma once

#include <cstdint>
#include <optional>

namespace e4m::ui_button {

// Events raised by one feed() or tick() call; each at most once per press.
struct Fired {
  bool setup = false;  // hold reached timing::kSetupHoldUs
  bool reset = false;  // hold reached timing::kResetHoldUs
};

// `pressed` is the logical level (the pin reads low when pressed).
// Time must not decrease between calls.
class Button {
 public:
  Fired feed(bool pressed, uint64_t now_us);
  // Fires holds while no input edge arrives.
  Fired tick(uint64_t now_us);
  // Earliest absolute time something can change; empty when idle.
  std::optional<uint64_t> next_due_us() const;

 private:
  Fired step(bool has_sample, bool pressed, uint64_t now_us);
  void fire_due(uint64_t now_us, Fired& out);

  bool held_ = false;       // debounced pressed state
  uint64_t press_us_ = 0;   // first pressed sample of the held press
  bool pending_ = false;    // raw level differs from held_ since pending_us_
  uint64_t pending_us_ = 0;
  bool setup_done_ = false;
  bool reset_done_ = false;
  uint64_t last_us_ = 0;
};

}  // namespace e4m::ui_button
