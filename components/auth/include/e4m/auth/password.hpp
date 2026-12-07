#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/auth/ports.hpp"

namespace e4m::auth {

constexpr size_t kSaltLen = 16;
constexpr size_t kHashLen = 32;
constexpr size_t kMinPasswordLen = 8;   // bytes
constexpr size_t kMaxPasswordLen = 64;  // bytes

constexpr uint32_t kMinIterations = 10000;
constexpr uint32_t kDefaultIterations = 10000;
// Cap so a corrupt blob cannot trip the 10 s task watchdog (hardware SHA
// runs a few us per iteration; the cap leaves a wide margin).
constexpr uint32_t kMaxIterations = 100000;

struct PasswordRecord {
  std::array<uint8_t, kSaltLen> salt{};
  std::array<uint8_t, kHashLen> hash{};
  uint32_t iterations = 0;
};

// Layout: salt[16] | hash[32] | iterations u32 little endian.
constexpr size_t kRecordSize = kSaltLen + kHashLen + 4;

// Length in bytes first (-> API error `length`), then content (-> `format`).
// Content: printable ASCII or well-formed UTF-8; no NUL, no C0/C1 controls.
enum class PolicyResult : uint8_t { Ok, TooShort, TooLong, BadChars };

PolicyResult check_password_policy(std::string_view password);

// Fails (nullopt) on a policy violation, iterations outside
// [kMinIterations, kMaxIterations] or a crypto error. Draws 16 salt bytes.
std::optional<PasswordRecord> make_record(
    std::string_view password, ICrypto& crypto, IRandom& random,
    uint32_t iterations = kDefaultIterations);

// Constant-time on the derived hash. Any doubt (bad record, crypto error,
// password above kMaxPasswordLen or containing NUL) is a false.
bool verify(const PasswordRecord& record, std::string_view password,
            ICrypto& crypto);

std::array<uint8_t, kRecordSize> serialize(const PasswordRecord& record);

// Exact length and in-range iterations required.
std::optional<PasswordRecord> deserialize(const uint8_t* data, size_t len);

}  // namespace e4m::auth
