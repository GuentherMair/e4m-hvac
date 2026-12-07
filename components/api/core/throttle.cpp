#include "e4m/api/throttle.hpp"

namespace e4m::api {

// Ages are unsigned differences, so a wrapping clock stays correct.
uint32_t SetupLimiter::wait_s(uint64_t now_us) const {
  if (count_ < kSetupAttempts) return 0;
  const uint64_t age = now_us - at_[next_];
  if (age >= kSetupRateWindowUs) return 0;
  return static_cast<uint32_t>((kSetupRateWindowUs - age + 999999) / 1000000);
}

uint32_t SetupLimiter::acquire(uint64_t now_us) {
  if (const uint32_t wait = wait_s(now_us)) return wait;
  if (count_ < kSetupAttempts) ++count_;
  at_[next_] = now_us;
  next_ = (next_ + 1) % kSetupAttempts;
  return 0;
}

bool LineThrottle::allow(uint64_t now_us) {
  if (used_ && now_us - last_us_ < kAuditGapUs) return false;
  used_ = true;
  last_us_ = now_us;
  return true;
}

}  // namespace e4m::api
