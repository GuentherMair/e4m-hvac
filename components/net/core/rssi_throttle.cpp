#include "e4m/net/rssi_throttle.hpp"

namespace e4m::net {

bool RssiThrottle::offer(int8_t rssi, uint64_t now_us) {
  if (have_) {
    const int delta = rssi > last_ ? rssi - last_ : last_ - rssi;
    if (delta < kRssiMinDeltaDb) return false;
    if (now_us - at_us_ < kRssiMinGapUs) return false;
  }
  note(rssi, now_us);
  return true;
}

}  // namespace e4m::net
