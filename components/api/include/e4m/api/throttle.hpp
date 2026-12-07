#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// ENGINE: limits on unauthenticated work, timed by the caller's clock.
namespace e4m::api {

constexpr size_t kSetupAttempts = 5;
constexpr uint64_t kSetupRateWindowUs = 60ull * 1000000;
constexpr uint64_t kAuditGapUs = 5ull * 1000000;

// At most kSetupAttempts per rolling window; refused calls do not count.
class SetupLimiter {
 public:
  // 0: allowed and counted. Else the Retry-After seconds (>= 1).
  uint32_t acquire(uint64_t now_us);
  uint32_t wait_s(uint64_t now_us) const;  // the same, counting nothing
  void clear() { count_ = next_ = 0; }

 private:
  std::array<uint64_t, kSetupAttempts> at_{};
  size_t count_ = 0;
  size_t next_ = 0;  // the oldest entry once full
};

// One line per kAuditGapUs, so an attacker cannot flush the log ring.
class LineThrottle {
 public:
  bool allow(uint64_t now_us);

 private:
  bool used_ = false;
  uint64_t last_us_ = 0;
};

}  // namespace e4m::api
