#pragma once

#include <cstdint>

#include "e4m/net/ports.hpp"

namespace e4m::net {

// Reconnect delays after consecutive failures: 1, 2, 4, 8, 16, 30 s, then
// 30 s, each with +-20 % jitter. Failure 0 (first attempt) has no delay.
class Backoff {
 public:
  explicit Backoff(IRandom& rng) : rng_(rng) {}

  // Records a failure and returns the delay before the next attempt.
  uint64_t next_delay_us();
  void reset() { failures_ = 0; }
  uint32_t failures() const { return failures_; }

  static uint64_t base_delay_us(uint32_t failure_no);
  // base * (0.8 .. 1.2), driven by one random draw.
  static uint64_t jittered(uint64_t base_us, uint32_t random);

 private:
  IRandom& rng_;
  uint32_t failures_ = 0;
};

}  // namespace e4m::net
