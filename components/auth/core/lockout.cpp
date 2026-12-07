#include "e4m/auth/lockout.hpp"

#include <cstring>

namespace e4m::auth {
namespace {

constexpr uint64_t kUsPerS = 1000000ull;

// 0 below the threshold, then 5 s doubling per failure up to the cap.
uint32_t lock_seconds(uint32_t failures, uint32_t threshold, uint32_t cap) {
  if (failures < threshold) return 0;
  uint32_t s = kLockoutFirstS;
  for (uint32_t n = threshold; n < failures && s < cap; ++n) s *= 2;
  return s < cap ? s : cap;
}

// True when this failure locked the counter.
template <class Counter>
bool count_failure(Counter& c, uint32_t threshold, uint32_t cap,
                   uint64_t now_us) {
  if (c.failures < UINT32_MAX) ++c.failures;
  const uint64_t span = lock_seconds(c.failures, threshold, cap) * kUsPerS;
  if (span == 0) return false;
  const uint64_t until =
      now_us > UINT64_MAX - span ? UINT64_MAX : now_us + span;
  if (until > c.locked_until_us) c.locked_until_us = until;
  return true;
}

uint32_t seconds_left(uint64_t until_us, uint32_t cap, uint64_t now_us) {
  if (now_us >= until_us) return 0;
  const uint64_t left_us = until_us - now_us;
  const uint64_t left_s = left_us / kUsPerS + (left_us % kUsPerS ? 1 : 0);
  // A clock that stepped back must not produce an absurd Retry-After.
  return left_s > cap ? cap : static_cast<uint32_t>(left_s);
}

}  // namespace

const LoginGuard::Slot* LoginGuard::find(std::string_view source) const {
  source = source.substr(0, kSourceMax);
  for (const Slot& s : slots_) {
    if (s.last_use != 0 &&
        std::string_view(s.source.data(), s.len) == source) {
      return &s;
    }
  }
  return nullptr;
}

LoginGuard::Slot& LoginGuard::claim(std::string_view source,
                                    uint64_t now_us) {
  if (const Slot* s = find(source)) return slots_[s - slots_.data()];
  // Free first (last_use 0), then unlocked before locked, then the oldest.
  Slot* victim = &slots_[0];
  for (Slot& s : slots_) {
    const bool locked = now_us < s.count.locked_until_us;
    const bool victim_locked = now_us < victim->count.locked_until_us;
    if (locked != victim_locked ? victim_locked
                                : s.last_use < victim->last_use) {
      victim = &s;
    }
  }
  *victim = Slot{};
  source = source.substr(0, kSourceMax);
  if (!source.empty()) {
    std::memcpy(victim->source.data(), source.data(), source.size());
  }
  victim->len = static_cast<uint8_t>(source.size());
  return *victim;
}

LoginCheck LoginGuard::check(std::string_view source, uint64_t now_us) const {
  uint32_t wait = seconds_left(global_.locked_until_us, kGlobalCapS, now_us);
  if (const Slot* s = find(source)) {
    const uint32_t own =
        seconds_left(s->count.locked_until_us, kLockoutCapS, now_us);
    if (own > wait) wait = own;
  }
  return LoginCheck{wait == 0, wait};
}

LockoutEffect LoginGuard::on_failure(std::string_view source,
                                     uint64_t now_us) {
  Slot& s = claim(source, now_us);
  s.last_use = ++uses_;
  LockoutEffect e;
  e.source =
      count_failure(s.count, kLockoutThreshold, kLockoutCapS, now_us);
  // One source alone must never reach the backstop: only its first few count.
  if (s.count.failures <= kLockoutThreshold) {
    e.global = count_failure(global_, kGlobalThreshold, kGlobalCapS, now_us);
  }
  return e;
}

void LoginGuard::on_success(std::string_view source) {
  if (const Slot* s = find(source)) slots_[s - slots_.data()] = Slot{};
  global_ = Counter{};
}

void LoginGuard::clear() {
  slots_.fill(Slot{});
  global_ = Counter{};
}

uint32_t LoginGuard::failures(std::string_view source) const {
  const Slot* s = find(source);
  return s != nullptr ? s->count.failures : 0;
}

}  // namespace e4m::auth
