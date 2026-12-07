#include "e4m/net/naming.hpp"

#include "e4m/settings/rules.hpp"

namespace e4m::net {
namespace {

constexpr char kUpper[] = "0123456789ABCDEF";
constexpr char kLower[] = "0123456789abcdef";

template <size_t N>
void put_hex(Text<N>& out, std::string_view prefix, const uint8_t* bytes,
             size_t count, const char* digits) {
  char buf[N];
  size_t n = 0;
  for (char c : prefix) buf[n++] = c;
  for (size_t i = 0; i < count; ++i) {
    buf[n++] = digits[bytes[i] >> 4];
    buf[n++] = digits[bytes[i] & 0x0F];
  }
  out.assign({buf, n});
}

}  // namespace

Text<11> setup_ap_ssid(const Mac& mac) {
  Text<11> t;
  put_hex(t, "HVAC-", mac.data() + 3, 3, kUpper);
  return t;
}

Text<12> setup_ap_password(const Mac& mac) {
  Text<12> t;
  put_hex(t, "", mac.data(), 6, kLower);
  return t;
}

Text<11> default_hostname(const Mac& mac) {
  Text<11> t;
  put_hex(t, "hvac-", mac.data() + 3, 3, kLower);
  return t;
}

bool is_valid_hostname(std::string_view name) {
  return !settings::check_hostname(name);
}

Text<32> effective_hostname(std::string_view configured, const Mac& mac) {
  Text<32> t;
  t.assign(is_valid_hostname(configured) ? configured
                                         : default_hostname(mac).view());
  return t;
}

bool is_valid_sta_ssid(std::string_view ssid) {
  if (ssid.empty() || ssid.size() > 32) return false;
  return ssid.find('\0') == std::string_view::npos;
}

bool is_valid_sta_psk(std::string_view psk) {
  return !settings::check_psk(psk);
}

}  // namespace e4m::net
