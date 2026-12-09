#pragma once

#include <cstdint>

namespace e4m::bus {

struct Stats {
  uint32_t posted = 0;   // accepted by the queue
  uint32_t dropped = 0;  // refused: queue full, bad size, not initialised
  // Slowest handler since boot; measured in debug builds only (0 otherwise).
  uint32_t slowest_handler_us = 0;
  uint32_t subscribers_used = 0;
  uint32_t subscribers_capacity = 0;
  uint32_t queue_peak = 0;          // most events ever queued at once
  uint32_t payload_peak_bytes = 0;  // most heap payload bytes ever in flight
  uint32_t coalesced = 0;           // latest-value posts absorbed
};

Stats stats();

}  // namespace e4m::bus
