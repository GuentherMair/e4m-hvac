#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "e4m/auth/ports.hpp"

namespace e4m::auth::testutil {

inline std::string to_hex(const uint8_t* p, size_t n) {
  static const char* d = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    s.push_back(d[p[i] >> 4]);
    s.push_back(d[p[i] & 15]);
  }
  return s;
}
inline std::string to_hex(const Digest& d) {
  return to_hex(d.data(), d.size());
}

inline int nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  return c - 'a' + 10;
}

inline std::vector<uint8_t> from_hex(std::string_view h) {
  std::vector<uint8_t> v;
  for (size_t i = 0; i + 1 < h.size(); i += 2) {
    v.push_back(static_cast<uint8_t>(nibble(h[i]) * 16 + nibble(h[i + 1])));
  }
  return v;
}

inline ByteView bytes(std::string_view s) { return ByteView(s); }
inline ByteView bytes(const std::vector<uint8_t>& v) {
  return ByteView(v.data(), v.size());
}

inline std::string repeat(char c, size_t n) { return std::string(n, c); }

}  // namespace e4m::auth::testutil
