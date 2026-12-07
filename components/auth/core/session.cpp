#include "e4m/auth/session.hpp"

#include <cstring>

#include "e4m/auth/ct.hpp"

namespace e4m::auth {
namespace {

uint64_t elapsed(uint64_t now, uint64_t then) {
  return now > then ? now - then : 0;
}

bool is_lower_hex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

}  // namespace

bool is_valid_token_format(std::string_view s) {
  if (s.size() != kTokenLen) return false;
  for (char c : s) {
    if (!is_lower_hex(c)) return false;
  }
  return true;
}

bool SessionTable::expired(const Slot& s, uint64_t now_us) {
  return elapsed(now_us, s.created_us) >= kSessionAbsoluteUs ||
         elapsed(now_us, s.last_seen_us) >= kSessionIdleUs;
}

void SessionTable::clear(Slot& s) {
  secure_zero(s.token.data(), s.token.size());
  s = Slot{};
}

// Every slot is compared, so timing does not reveal which one matched.
int SessionTable::find(std::string_view token) const {
  if (!is_valid_token_format(token)) return -1;
  int found = -1;
  for (size_t i = 0; i < slots_.size(); ++i) {
    const bool same = ct_equal(
        ByteView(token), ByteView(std::string_view(slots_[i].token.data(),
                                                   slots_[i].token.size())));
    found = (same && slots_[i].used) ? static_cast<int>(i) : found;
  }
  return found;
}

size_t SessionTable::pick_slot(uint64_t now_us) const {
  for (size_t i = 0; i < slots_.size(); ++i) {
    if (!slots_[i].used) return i;
  }
  for (size_t i = 0; i < slots_.size(); ++i) {
    if (expired(slots_[i], now_us)) return i;
  }
  size_t lru = 0;
  for (size_t i = 1; i < slots_.size(); ++i) {
    if (slots_[i].use_seq < slots_[lru].use_seq) lru = i;
  }
  return lru;
}

std::optional<Token> SessionTable::create(uint64_t now_us) {
  static const char kHex[] = "0123456789abcdef";
  Token tok;
  bool unique = false;
  for (int attempt = 0; attempt < 3 && !unique; ++attempt) {
    uint8_t raw[kTokenLen / 2];
    random_.fill(raw, sizeof raw);
    for (size_t i = 0; i < sizeof raw; ++i) {
      tok.chars[2 * i] = kHex[raw[i] >> 4];
      tok.chars[2 * i + 1] = kHex[raw[i] & 15];
    }
    secure_zero(raw, sizeof raw);
    unique = find(tok.view()) < 0;
  }
  if (!unique) return std::nullopt;

  Slot& slot = slots_[pick_slot(now_us)];
  clear(slot);
  slot.used = true;
  slot.token = tok.chars;
  slot.created_us = now_us;
  slot.last_seen_us = now_us;
  slot.use_seq = ++seq_;
  return tok;
}

bool SessionTable::validate(std::string_view token, uint64_t now_us) {
  const int idx = find(token);
  if (idx < 0) return false;
  Slot& slot = slots_[static_cast<size_t>(idx)];
  if (expired(slot, now_us)) {
    clear(slot);
    return false;
  }
  if (now_us > slot.last_seen_us) slot.last_seen_us = now_us;
  slot.use_seq = ++seq_;
  return true;
}

bool SessionTable::alive(std::string_view token, uint64_t now_us) const {
  const int idx = find(token);
  return idx >= 0 && !expired(slots_[static_cast<size_t>(idx)], now_us);
}

bool SessionTable::revoke(std::string_view token) {
  const int idx = find(token);
  if (idx < 0) return false;
  clear(slots_[static_cast<size_t>(idx)]);
  return true;
}

size_t SessionTable::revoke_all_except(std::string_view token) {
  const int keep = find(token);
  size_t killed = 0;
  for (size_t i = 0; i < slots_.size(); ++i) {
    if (!slots_[i].used || static_cast<int>(i) == keep) continue;
    clear(slots_[i]);
    ++killed;
  }
  return killed;
}

size_t SessionTable::revoke_all() { return revoke_all_except({}); }

size_t SessionTable::size() const {
  size_t n = 0;
  for (const Slot& s : slots_) n += s.used ? 1 : 0;
  return n;
}

}  // namespace e4m::auth
