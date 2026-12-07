#include "e4m/settings/group_auth.hpp"

#include <cstring>

namespace e4m::settings {

void AuthCodec::validate(const Value&, const Patch& p, Errors& errs) {
  if (p.data == nullptr || p.len == 0) {
    errs.add("auth", ErrorCode::Required);
  } else if (p.len > kAuthMax) {
    errs.add("auth", ErrorCode::Length);
  }
}

AuthRecord AuthCodec::apply(const Value&, const Patch& p) {
  AuthRecord r;
  std::memcpy(r.data.data(), p.data, p.len);
  r.len = static_cast<uint8_t>(p.len);
  return r;
}

size_t AuthCodec::serialize(const Value& v, uint8_t* out, size_t cap) {
  if (v.len == 0 || v.len > cap) return 0;
  std::memcpy(out, v.data.data(), v.len);
  return v.len;
}

bool AuthCodec::deserialize(uint8_t, const uint8_t* p, size_t n, Value& out) {
  if (n == 0 || n > kAuthMax) return false;
  Value v;
  std::memcpy(v.data.data(), p, n);
  v.len = static_cast<uint8_t>(n);
  out = v;
  return true;
}

}  // namespace e4m::settings
