#include "e4m/api/http_glue.hpp"

#include <cstring>

#include "e4m/net/captive.hpp"

namespace e4m::api {

std::string_view status_line(uint16_t status) {
  switch (status) {
    case 200: return "200 OK";
    case 202: return "202 Accepted";
    case 204: return "204 No Content";
    case 302: return "302 Found";
    case 304: return "304 Not Modified";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 429: return "429 Too Many Requests";
    case 500: return "500 Internal Server Error";
    case 503: return "503 Service Unavailable";
    default: break;
  }
  return "500 Internal Server Error";
}

Target split_target(std::string_view uri) {
  const size_t q = uri.find('?');
  if (q == std::string_view::npos) return {uri, {}};
  return {uri.substr(0, q), uri.substr(q + 1)};
}

bool has_chunked(std::string_view te) {
  constexpr std::string_view kWord = "chunked";
  if (te.size() < kWord.size()) return false;
  for (size_t i = 0; i + kWord.size() <= te.size(); ++i) {
    size_t k = 0;
    for (; k < kWord.size(); ++k) {
      char c = te[i + k];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
      if (c != kWord[k]) break;
    }
    if (k == kWord.size()) return true;
  }
  return false;
}

Interface interface_for_local_ip(const uint8_t ip4[4]) {
  return std::memcmp(ip4, net::kApIp4, 4) == 0 ? Interface::Ap
                                               : Interface::Sta;
}

namespace {

// ::ffff:a.b.c.d, how the dual stack listener shows IPv4.
bool is_v4_mapped(const uint8_t ip6[16]) {
  for (size_t i = 0; i < 10; ++i) {
    if (ip6[i] != 0) return false;
  }
  return ip6[10] == 0xFF && ip6[11] == 0xFF;
}

}  // namespace

Interface interface_for_local_ip6(const uint8_t ip6[16]) {
  if (!is_v4_mapped(ip6)) return Interface::Sta;
  return interface_for_local_ip(ip6 + 12);
}

size_t format_peer_ip4(const uint8_t ip4[4], char* out) {
  size_t n = 0;
  for (size_t i = 0; i < 4; ++i) {
    if (i != 0) out[n++] = '.';
    n += format_u64(ip4[i], out + n);
  }
  return n;
}

size_t format_peer_ip6(const uint8_t ip6[16], char* out) {
  if (is_v4_mapped(ip6)) return format_peer_ip4(ip6 + 12, out);
  constexpr char kHex[] = "0123456789abcdef";
  size_t n = 0;
  for (size_t i = 0; i < 16; i += 2) {
    if (i != 0) out[n++] = ':';
    const unsigned group = static_cast<unsigned>(ip6[i]) << 8 | ip6[i + 1];
    int shift = 12;
    while (shift > 0 && (group >> shift) == 0) shift -= 4;
    for (; shift >= 0; shift -= 4) out[n++] = kHex[(group >> shift) & 0xF];
  }
  return n;
}

size_t format_u64(uint64_t v, char* out) {
  char tmp[20];
  size_t n = 0;
  do {
    tmp[n++] = static_cast<char>('0' + v % 10);
    v /= 10;
  } while (v != 0);
  for (size_t i = 0; i < n; ++i) out[i] = tmp[n - 1 - i];
  return n;
}

}  // namespace e4m::api
