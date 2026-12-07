#pragma once

#include <cstdint>

namespace e4m::mqtt_bridge {

// At most one event per period. Time is a monotonic microsecond counter.
class Throttle {
 public:
  constexpr explicit Throttle(uint64_t period_us = 0) : period_(period_us) {}

  void set_period(uint64_t period_us) { period_ = period_us; }
  uint64_t period() const { return period_; }

  bool fired() const { return fired_; }
  // True when never fired, or when a full period has passed.
  bool ready(uint64_t now) const { return now >= ready_at(); }
  // Earliest time the next event may happen; 0 when it never fired.
  uint64_t ready_at() const {
    if (!fired_) return 0;
    return last_ > UINT64_MAX - period_ ? UINT64_MAX : last_ + period_;
  }
  void mark(uint64_t now) {
    fired_ = true;
    last_ = now;
  }
  void reset() { fired_ = false; }

 private:
  uint64_t period_;
  uint64_t last_ = 0;
  bool fired_ = false;
};

}  // namespace e4m::mqtt_bridge
