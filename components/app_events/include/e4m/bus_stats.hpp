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
};

Stats stats();

}  // namespace e4m::bus
