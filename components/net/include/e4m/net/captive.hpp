#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace e4m::net {

// Setup AP network: 192.168.4.1/24, DHCP on.
constexpr uint8_t kApIp4[4] = {192, 168, 4, 1};
constexpr std::string_view kApIpText = "192.168.4.1";

// Classic UDP DNS limit; larger packets are not served.
constexpr size_t kDnsMaxPacket = 512;

// Wildcard DNS: IN/A -> kApIp4, other IN types -> empty NOERROR. Returns the
// response length, or 0 for anything not understood (truncated, compressed,
// non-query, several questions, other classes, buffer too small).
size_t captive_dns_answer(const uint8_t* query, size_t len, uint8_t* out,
                          size_t out_cap);

// Connectivity-check URLs of Android, Apple, Windows and Firefox. A query
// string is ignored; matching is exact and case-sensitive.
bool is_captive_probe_path(std::string_view path);

}  // namespace e4m::net
