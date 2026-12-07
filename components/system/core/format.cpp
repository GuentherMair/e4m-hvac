#include "e4m/system/format.hpp"

namespace e4m::system {

namespace {

template <size_t N>
void put(Text<N>& t, char c) {
  if (t.len < N) t.buf[t.len++] = c;
}

template <size_t N>
void put_dec(Text<N>& t, uint64_t v) {
  char digits[20];
  size_t n = 0;
  do {
    digits[n++] = char('0' + v % 10);
    v /= 10;
  } while (v != 0);
  while (n > 0) put(t, digits[--n]);
}

template <size_t N>
void put_hex_byte(Text<N>& t, uint8_t b) {
  constexpr char kHex[] = "0123456789abcdef";
  put(t, kHex[b >> 4]);
  put(t, kHex[b & 0x0F]);
}

}  // namespace

UptimeText format_uptime(uint64_t seconds) {
  const uint64_t units[4] = {seconds / 86400, seconds % 86400 / 3600,
                             seconds % 3600 / 60, seconds % 60};
  const char names[4] = {'d', 'h', 'm', 's'};

  size_t first = 0;
  while (first < 3 && units[first] == 0) ++first;

  UptimeText out;
  for (size_t i = first; i < 4; ++i) {
    put_dec(out, units[i]);
    put(out, names[i]);
  }
  return out;
}

MacText format_hex_mac(const Mac& mac, char sep) {
  MacText out;
  for (size_t i = 0; i < mac.size(); ++i) {
    if (i != 0 && sep != '\0') put(out, sep);
    put_hex_byte(out, mac[i]);
  }
  return out;
}

MacText format_mac_suffix(const Mac& mac) {
  MacText out;
  for (size_t i = mac.size() - 3; i < mac.size(); ++i) {
    put_hex_byte(out, mac[i]);
  }
  return out;
}

}  // namespace e4m::system
