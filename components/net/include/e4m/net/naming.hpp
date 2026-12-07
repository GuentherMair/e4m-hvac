#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace e4m::net {

using Mac = std::array<uint8_t, 6>;

// Fixed-capacity string, no heap, no terminator.
template <size_t N>
class Text {
 public:
  std::string_view view() const { return {chars_.data(), len_}; }
  bool assign(std::string_view s) {
    if (s.size() > N) return false;
    std::copy(s.begin(), s.end(), chars_.begin());
    len_ = s.size();
    return true;
  }

 private:
  std::array<char, N> chars_{};
  size_t len_ = 0;
};

// "HVAC-" + last 3 MAC bytes as uppercase hex.
Text<11> setup_ap_ssid(const Mac& mac);

// Full MAC as 12 lowercase hex digits. A deterrent against drive-by joins
// (the SSID leaks half of it), NOT a secret.
Text<12> setup_ap_password(const Mac& mac);

// "hvac-" + last 3 MAC bytes as lowercase hex.
Text<11> default_hostname(const Mac& mac);

// DNS label, as settings::check_hostname decides.
bool is_valid_hostname(std::string_view name);

// `configured` when valid, else default_hostname(mac).
Text<32> effective_hostname(std::string_view configured, const Mac& mac);

// 1..32 bytes, no NUL.
bool is_valid_sta_ssid(std::string_view ssid);

// Empty (open) or a passphrase, as settings::check_psk decides.
bool is_valid_sta_psk(std::string_view psk);

}  // namespace e4m::net
