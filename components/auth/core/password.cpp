#include "e4m/auth/password.hpp"

#include <cstring>

#include "e4m/auth/ct.hpp"

namespace e4m::auth {
namespace {

bool iterations_ok(uint32_t it) {
  return it >= kMinIterations && it <= kMaxIterations;
}

// Length of the well-formed sequence at s[i] (1..4), or 0 if malformed.
// Follows the Unicode table: no overlongs, no surrogates, max U+10FFFF.
size_t utf8_sequence_len(std::string_view s, size_t i) {
  const auto at = [&](size_t k) { return static_cast<uint8_t>(s[k]); };
  const uint8_t b0 = at(i);
  const size_t left = s.size() - i;
  const auto cont = [&](size_t k, uint8_t lo, uint8_t hi) {
    return k < left && at(i + k) >= lo && at(i + k) <= hi;
  };
  if (b0 >= 0xC2 && b0 <= 0xDF) return cont(1, 0x80, 0xBF) ? 2 : 0;
  if (b0 >= 0xE0 && b0 <= 0xEF) {
    uint8_t lo = 0x80, hi = 0xBF;
    if (b0 == 0xE0) lo = 0xA0;
    if (b0 == 0xED) hi = 0x9F;
    return cont(1, lo, hi) && cont(2, 0x80, 0xBF) ? 3 : 0;
  }
  if (b0 >= 0xF0 && b0 <= 0xF4) {
    uint8_t lo = 0x80, hi = 0xBF;
    if (b0 == 0xF0) lo = 0x90;
    if (b0 == 0xF4) hi = 0x8F;
    return cont(1, lo, hi) && cont(2, 0x80, 0xBF) && cont(3, 0x80, 0xBF) ? 4
                                                                         : 0;
  }
  return 0;
}

void put_le32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

uint32_t get_le32(const uint8_t* p) {
  return uint32_t{p[0]} | (uint32_t{p[1]} << 8) | (uint32_t{p[2]} << 16) |
         (uint32_t{p[3]} << 24);
}

}  // namespace

PolicyResult check_password_policy(std::string_view pw) {
  if (pw.size() < kMinPasswordLen) return PolicyResult::TooShort;
  if (pw.size() > kMaxPasswordLen) return PolicyResult::TooLong;
  size_t i = 0;
  while (i < pw.size()) {
    const uint8_t b = static_cast<uint8_t>(pw[i]);
    if (b < 0x80) {
      if (b < 0x20 || b == 0x7F) return PolicyResult::BadChars;
      ++i;
      continue;
    }
    const size_t n = utf8_sequence_len(pw, i);
    if (n == 0) return PolicyResult::BadChars;
    // U+0080..U+009F are C1 controls: C2 80 .. C2 9F.
    if (b == 0xC2 && static_cast<uint8_t>(pw[i + 1]) < 0xA0) {
      return PolicyResult::BadChars;
    }
    i += n;
  }
  return PolicyResult::Ok;
}

std::optional<PasswordRecord> make_record(std::string_view password,
                                          ICrypto& crypto, IRandom& random,
                                          uint32_t iterations) {
  if (check_password_policy(password) != PolicyResult::Ok) return std::nullopt;
  if (!iterations_ok(iterations)) return std::nullopt;
  PasswordRecord rec;
  random.fill(rec.salt.data(), rec.salt.size());
  rec.iterations = iterations;
  if (!crypto.pbkdf2_hmac_sha256(ByteView(password), ByteView(rec.salt),
                                 iterations, rec.hash)) {
    return std::nullopt;
  }
  return rec;
}

bool verify(const PasswordRecord& record, std::string_view password,
            ICrypto& crypto) {
  if (password.size() > kMaxPasswordLen) return false;
  // HMAC zero-pads its key, so "pw" and "pw\0" would derive the same hash.
  if (password.find('\0') != std::string_view::npos) return false;
  if (!iterations_ok(record.iterations)) return false;
  Digest derived{};
  const bool ok = crypto.pbkdf2_hmac_sha256(
      ByteView(password), ByteView(record.salt), record.iterations, derived);
  const bool same =
      ok && ct_equal(ByteView(derived), ByteView(record.hash));
  secure_zero(derived.data(), derived.size());
  return same;
}

std::array<uint8_t, kRecordSize> serialize(const PasswordRecord& record) {
  std::array<uint8_t, kRecordSize> out{};
  std::memcpy(out.data(), record.salt.data(), kSaltLen);
  std::memcpy(out.data() + kSaltLen, record.hash.data(), kHashLen);
  put_le32(out.data() + kSaltLen + kHashLen, record.iterations);
  return out;
}

std::optional<PasswordRecord> deserialize(const uint8_t* data, size_t len) {
  if (data == nullptr || len != kRecordSize) return std::nullopt;
  PasswordRecord rec;
  std::memcpy(rec.salt.data(), data, kSaltLen);
  std::memcpy(rec.hash.data(), data + kSaltLen, kHashLen);
  rec.iterations = get_le32(data + kSaltLen + kHashLen);
  if (!iterations_ok(rec.iterations)) return std::nullopt;
  return rec;
}

}  // namespace e4m::auth
