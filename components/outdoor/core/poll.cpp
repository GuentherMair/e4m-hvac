#include "e4m/outdoor/poll.hpp"

#include <algorithm>

namespace e4m::outdoor {

uint32_t poll_delay_s(uint32_t interval_s, uint32_t failures) {
  if (failures == 0) return interval_s;
  // 30 << 27 is the last step below 2^32; the interval caps far earlier.
  const uint32_t shift = std::min<uint32_t>(failures - 1, 27);
  return std::min<uint32_t>(kRetryFirstS << shift, interval_s);
}

}  // namespace e4m::outdoor
