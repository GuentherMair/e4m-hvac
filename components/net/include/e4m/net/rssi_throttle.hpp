#pragma once

#include <cstdint>

namespace e4m::net {

constexpr int kRssiMinDeltaDb = 5;
constexpr uint64_t kRssiMinGapUs = 10ull * 1000000ull;

// NET_RSSI rule: report a change of >= 5 dB, at most once per 10 s.
class RssiThrottle {
 public:
  // Forget the last report (new connection); the next sample is reported.
  void reset() { have_ = false; }
  // Records a report made elsewhere (the StaUp event carries one).
  void note(int8_t rssi, uint64_t now_us) {
    have_ = true;
    last_ = rssi;
    at_us_ = now_us;
  }
  // True when `rssi` should be published now (and remembers it).
  bool offer(int8_t rssi, uint64_t now_us);

 private:
  bool have_ = false;
  int8_t last_ = 0;
  uint64_t at_us_ = 0;
};

}  // namespace e4m::net
