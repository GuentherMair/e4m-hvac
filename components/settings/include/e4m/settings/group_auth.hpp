#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "e4m/settings/device_context.hpp"
#include "e4m/settings/result.hpp"
#include "e4m/types.hpp"

// PLATFORM group: an opaque credential record owned by the auth component.
// This engine stores and loads the bytes; it never interprets them.
namespace e4m::settings {

constexpr size_t kAuthMax = 64;

struct AuthRecord {
  std::array<uint8_t, kAuthMax> data{};
  uint8_t len = 0;  // 0 = absent (first boot / setup mode)

  friend bool operator==(const AuthRecord& a, const AuthRecord& b) {
    return a.len == b.len && a.data == b.data;
  }
};

// Replaces the whole record; `data` is only read during the call.
struct AuthPatch {
  const uint8_t* data = nullptr;
  size_t len = 0;
};

struct AuthPublic {
  bool set = false;
};

inline AuthPublic public_view(const AuthRecord& r) {
  return AuthPublic{r.len != 0};
}

struct AuthCodec {
  using Value = AuthRecord;
  using Patch = AuthPatch;
  using Public = AuthPublic;
  static constexpr ConfigGroup kGroup = ConfigGroup::Auth;
  static constexpr const char* kKey = "auth";
  static constexpr uint8_t kVersion = 1;
  static constexpr size_t kMaxPayload = kAuthMax;

  static Value defaults(const DeviceContext&) { return AuthRecord{}; }
  static void validate(const Value& current, const Patch& patch, Errors& errs);
  static Value apply(const Value& current, const Patch& patch);
  static size_t serialize(const Value& v, uint8_t* out, size_t cap);
  static bool deserialize(uint8_t version, const uint8_t* p, size_t n,
                          Value& out);
  static Public public_view(const Value& v) { return settings::public_view(v); }
};

}  // namespace e4m::settings
