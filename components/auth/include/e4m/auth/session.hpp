#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/auth/ports.hpp"

namespace e4m::auth {

constexpr size_t kMaxSessions = 4;
constexpr size_t kTokenLen = 32;  // 128 bits as lowercase hex
constexpr uint64_t kSessionIdleUs = 30ull * 60 * 1000000;
constexpr uint64_t kSessionAbsoluteUs = 12ull * 60 * 60 * 1000000;

// 32 lowercase hex chars. Never log it.
struct Token {
  std::array<char, kTokenLen> chars{};
  std::string_view view() const { return {chars.data(), chars.size()}; }
};

bool is_valid_token_format(std::string_view s);

// Times are microseconds from IClock::now_us(), passed in by the caller.
// A session dies when idle >= 30 min or age >= 12 h (limits are exclusive
// of the last valid microsecond). Clocks that step back count as 0 elapsed.
class SessionTable {
 public:
  explicit SessionTable(IRandom& random) : random_(random) {}

  // Reuses an empty or expired slot, else evicts the least recently used.
  // Empty only if the generator is stuck (token already in use).
  std::optional<Token> create(uint64_t now_us);

  // True for a live token; also restarts its idle timer.
  bool validate(std::string_view token, uint64_t now_us);

  // Same verdict without touching the idle timer or the LRU order: for
  // long-lived streams that must not keep a session alive. Expired slots are
  // left for validate/create to clear.
  bool alive(std::string_view token, uint64_t now_us) const;

  bool revoke(std::string_view token);
  // Keeps the session matching `token` (if any); returns how many died.
  size_t revoke_all_except(std::string_view token);
  size_t revoke_all();

  size_t size() const;  // occupied slots, expired ones included until seen

 private:
  struct Slot {
    bool used = false;
    std::array<char, kTokenLen> token{};
    uint64_t created_us = 0;
    uint64_t last_seen_us = 0;
    uint64_t use_seq = 0;
  };

  int find(std::string_view token) const;
  static bool expired(const Slot& s, uint64_t now_us);
  size_t pick_slot(uint64_t now_us) const;
  void clear(Slot& s);

  IRandom& random_;
  std::array<Slot, kMaxSessions> slots_{};
  uint64_t seq_ = 0;
};

}  // namespace e4m::auth
