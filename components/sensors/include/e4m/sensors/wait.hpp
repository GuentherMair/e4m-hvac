#pragma once

#include <cstdint>

namespace e4m::sensors {

// Whole milliseconds the sensors task may sleep before `due_us`. Rounds up
// so the wake is never early (no spin on a sub-millisecond remainder); capped.
constexpr uint32_t ms_until(uint64_t due_us, uint64_t now_us,
                            uint32_t cap_ms) {
  if (due_us <= now_us) return 0;
  const uint64_t left = due_us - now_us;
  if (left >= uint64_t{cap_ms} * 1000) return cap_ms;
  return static_cast<uint32_t>((left + 999) / 1000);
}

}  // namespace e4m::sensors
