#include "e4m/ota/confirm_policy.hpp"

namespace e4m::ota {

void ConfirmPolicy::arm(uint64_t now_us) {
  armed_ = true;
  armed_at_us_ = now_us;
}

ConfirmAction ConfirmPolicy::tick(uint64_t now_us) {
  if (!pending() || !armed_) return ConfirmAction::None;

  const bool link = net_up_ || ap_up_;
  const bool stable = now_us >= armed_at_us_ &&
                      now_us - armed_at_us_ >= kStableUs;
  if (!(setup_reached_ || (link && http_ && stable))) {
    return ConfirmAction::None;
  }
  confirmed_ = true;
  return ConfirmAction::MarkValid;
}

}  // namespace e4m::ota
