#pragma once

#include <cstdint>

namespace e4m::outdoor {

constexpr uint32_t kRetryFirstS = 30;

// Seconds to wait before the next REST request. A success waits the whole
// interval; failures retry after 30 s, doubling, never beyond the interval.
uint32_t poll_delay_s(uint32_t interval_s, uint32_t failures);

}  // namespace e4m::outdoor
