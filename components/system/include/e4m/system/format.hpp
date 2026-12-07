#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace e4m::system {

// Fixed-capacity text, always NUL terminated.
template <size_t N>
struct Text {
  std::array<char, N + 1> buf{};
  size_t len = 0;

  std::string_view view() const { return {buf.data(), len}; }
  const char* c_str() const { return buf.data(); }
  size_t size() const { return len; }
};

// Longest possible: 15 digit days + "d23h59m59s".
using UptimeText = Text<32>;
// "aa:bb:cc:dd:ee:ff"
using MacText = Text<17>;
using Mac = std::array<uint8_t, 6>;

// Compact uptime such as "3d4h5m6s". Leading zero units are dropped, inner
// ones kept ("1h0m5s"), seconds always shown ("0s"). Exact for any uint64.
UptimeText format_uptime(uint64_t seconds);

// 12 lowercase hex digits in network order ("aabbcc112233"), or with `sep`
// between bytes when non-zero.
MacText format_hex_mac(const Mac& mac, char sep = '\0');

// Last 3 bytes, 6 lowercase hex digits ("112233"), for names and ids.
MacText format_mac_suffix(const Mac& mac);

}  // namespace e4m::system
