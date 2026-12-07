#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/api/http.hpp"

// Pure helpers of the esp_http_server adapter.
namespace e4m::api {

struct HeaderPair {
  std::string_view name;
  std::string_view value;  // all values are string literals: NUL terminated
};

// On every HTML and asset reply (also 304). The UI needs nothing beyond its
// own origin; tools/mock_server.py sends the same and test/web compares.
constexpr std::string_view kContentSecurityPolicy =
    "default-src 'none'; script-src 'self'; style-src 'self'; "
    "img-src 'self' data:; connect-src 'self'; base-uri 'none'; "
    "frame-ancestors 'none'; form-action 'self'";
constexpr HeaderPair kDocumentHeaders[] = {
    {"Content-Security-Policy", kContentSecurityPolicy},
    {"X-Frame-Options", "DENY"},
    {"Referrer-Policy", "no-referrer"},
    {"X-Content-Type-Options", "nosniff"},
};
// API replies add Cache-Control from Response::cache.
constexpr HeaderPair kApiHeaders[] = {
    {"X-Content-Type-Options", "nosniff"},
};

// "200 OK" ... for the status codes the API can produce; anything else is
// answered as "500 Internal Server Error".
std::string_view status_line(uint16_t status);

struct Target {
  std::string_view path;
  std::string_view query;
};
// Splits "/a/b?x=1" at the first '?'. The fragment is not part of a request
// target, a '#' stays in the path (the router then refuses it).
Target split_target(std::string_view uri);

// Transfer-Encoding value announces a chunked body (case-insensitive).
bool has_chunked(std::string_view transfer_encoding);

// 192.168.4.1 reached us over the SoftAP interface; anything else over STA.
Interface interface_for_local_ip(const uint8_t ip4[4]);
// Same for the dual-stack listener, whose IPv4 peers show as ::ffff:a.b.c.d.
// A native IPv6 address never counts as the AP (no IPv6 on the SoftAP).
Interface interface_for_local_ip6(const uint8_t ip6[16]);

// Longest peer address text: eight full IPv6 groups.
constexpr size_t kPeerTextMax = 39;
// Source address as text (no NUL); returns the length. A v4-mapped address
// prints as the dotted quad, other IPv6 as groups without "::".
size_t format_peer_ip4(const uint8_t ip4[4], char* out);
size_t format_peer_ip6(const uint8_t ip6[16], char* out);

// Decimal text of v (no NUL); returns the length (<= 20).
size_t format_u64(uint64_t v, char* out);

}  // namespace e4m::api
