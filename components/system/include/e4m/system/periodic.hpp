#pragma once

#include <cstdint>

namespace e4m::system {

// A due time in 64-bit milliseconds of uptime: the health report and the
// 1 s drop-warning limiter. A stall yields one report, not a burst.
class Periodic {
 public:
  constexpr Periodic(uint64_t first_ms, uint64_t period_ms)
      : next_(first_ms), period_(period_ms == 0 ? 1 : period_ms) {}

  // True once per period when `up_ms` reached the due time.
  bool take(uint64_t up_ms) {
    if (up_ms < next_) return false;
    next_ += period_;
    if (next_ <= up_ms) next_ = up_ms + period_;
    return true;
  }

  // Milliseconds to sleep until due: at least 1, at most `cap_ms`.
  uint32_t wait_ms(uint64_t up_ms, uint32_t cap_ms) const {
    if (up_ms >= next_) return 1;
    const uint64_t left = next_ - up_ms;
    return left > cap_ms ? cap_ms : static_cast<uint32_t>(left);
  }

 private:
  uint64_t next_;
  uint64_t period_;
};

}  // namespace e4m::system
