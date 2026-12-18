#pragma once

#include <cstdint>

#include "e4m/product_events.hpp"

namespace e4m::sensors {

// SysEvent::Rebooting: flush the learned state unless a factory reset is
// about to erase it (a late save could outlive the erase).
constexpr bool save_before_reboot(RebootReason reason) {
  return reason != RebootReason::FactoryReset;
}

// When the BSEC2 state blob goes to NVS: every `period` while the IAQ
// accuracy is usable, and on request (planned reboot). A state saved while
// the algorithm is still stabilising (accuracy 0) must not replace a good one.
class StateSavePolicy {
 public:
  static constexpr uint64_t kDefaultPeriodUs = 4ull * 3600 * 1000000;
  static constexpr uint8_t kMinAccuracy = 1;
  static constexpr uint8_t kMaxAccuracy = 3;

  explicit StateSavePolicy(uint64_t period_us = kDefaultPeriodUs)
      : period_us_(period_us) {}

  // The sensor (re)started: the first periodic save is one period away.
  void reset(uint64_t now_us) { last_us_ = now_us; }
  void saved(uint64_t now_us) { last_us_ = now_us; }

  bool allowed(uint8_t accuracy) const {
    return accuracy >= kMinAccuracy && accuracy <= kMaxAccuracy;
  }
  bool due(uint64_t now_us, uint8_t accuracy) const {
    return allowed(accuracy) && now_us >= last_us_ &&
           now_us - last_us_ >= period_us_;
  }
  uint64_t next_due_us() const { return last_us_ + period_us_; }

 private:
  uint64_t period_us_;
  uint64_t last_us_ = 0;
};

}  // namespace e4m::sensors
