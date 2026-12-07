#include "e4m/api/request_guard.hpp"

namespace e4m::api {

bool RateGuard::ok(uint64_t now_us) {
  if (elapsed_us(now_us, window_start_) < kOtaWindowUs) return true;
  if (bytes_ < kOtaWindowMinBytes) return false;
  window_start_ = now_us;
  bytes_ = 0;
  return true;
}

void RequestWatch::activity(int fd, uint64_t now_us) {
  if (!active_ || fd != fd_ || elapsed_us(now_us, last_) > kRequestStaleUs) {
    active_ = true;
    exempt_ = false;
    fired_ = false;
    fd_ = fd;
    start_ = now_us;
  }
  last_ = now_us;
}

bool RequestWatch::over_budget(int fd, uint64_t now_us) const {
  if (fd >= 0 && fd == closing_fd_ && elapsed_us(now_us, closing_at_) >= kCloseDrainUs) {
    return true;
  }
  return active_ && !exempt_ && fd == fd_ &&
         elapsed_us(now_us, start_) >= kRequestBudgetUs;
}

int RequestWatch::overdue(uint64_t now_us) {
  if (!active_ || fired_) return -1;
  // No I/O for a while: the handler is computing or the request was dropped
  // without finished(); there is no blocked call to cut.
  if (elapsed_us(now_us, last_) > kRequestStaleUs) {
    active_ = false;
    return -1;
  }
  if (exempt_ || elapsed_us(now_us, start_) < kRequestBudgetUs) return -1;
  fired_ = true;
  return fd_;
}

}  // namespace e4m::api
