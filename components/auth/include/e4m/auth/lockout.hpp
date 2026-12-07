#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace e4m::auth {

constexpr uint32_t kLockoutThreshold = 5;  // consecutive failures of a source
constexpr uint32_t kLockoutFirstS = 5;
constexpr uint32_t kLockoutCapS = 300;
constexpr uint32_t kGlobalThreshold = 20;  // counted, no success between
constexpr uint32_t kGlobalCapS = 60;
constexpr size_t kLockoutSlots = 8;
constexpr size_t kSourceMax = 39;  // longest address text; longer is cut

struct LoginCheck {
  bool allowed = true;
  uint32_t retry_after_s = 0;  // >= 1 when locked (rounded up), else 0
};

// Which locks one failure started or renewed.
struct LockoutEffect {
  bool source = false;
  bool global = false;
};

// Per source plus a global backstop (fed by a source's first 5 failures); locks
// of 5 s, doubling to the caps. Call check(), verify, then on_failure/success.
class LoginGuard {
 public:
  LoginCheck check(std::string_view source, uint64_t now_us) const;
  LockoutEffect on_failure(std::string_view source, uint64_t now_us);
  // Clears this source and the global counter, no other source.
  void on_success(std::string_view source);
  void clear();  // physical presence: every counter and lock
  uint32_t failures(std::string_view source) const;  // 0 if not tracked
  uint32_t global_failures() const { return global_.failures; }

 private:
  struct Counter {
    uint32_t failures = 0;
    uint64_t locked_until_us = 0;
  };
  struct Slot {
    std::array<char, kSourceMax> source{};
    uint8_t len = 0;
    uint64_t last_use = 0;  // order of the last failure; 0 = free
    Counter count;
  };
  const Slot* find(std::string_view source) const;
  // The slot of `source`, taking over the least valuable one if needed.
  Slot& claim(std::string_view source, uint64_t now_us);

  std::array<Slot, kLockoutSlots> slots_{};
  Counter global_;
  uint64_t uses_ = 0;
};

}  // namespace e4m::auth
