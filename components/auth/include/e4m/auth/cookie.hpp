#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

#include "e4m/auth/session.hpp"

namespace e4m::auth {

// Longer Cookie headers are ignored as if absent (bounded work, hostile
// input). Browsers cap a host's cookies near 4 KB anyway.
constexpr size_t kMaxCookieHeaderLen = 4096;

// A header value built in a fixed buffer (no heap).
struct CookieLine {
  std::array<char, 96> buf{};
  size_t len = 0;
  std::string_view view() const { return {buf.data(), len}; }
};

// `sid=<token>; HttpOnly; SameSite=Strict; Path=/` (a session cookie, no
// Secure flag: the device speaks plain HTTP). Empty unless `token` is a
// well-formed token, so it can never carry header-injection bytes.
std::optional<CookieLine> build_set_cookie(std::string_view token);

// Same attributes, empty value, `Max-Age=0`: used by logout.
CookieLine build_clear_cookie();

// The token of the single `sid` cookie in a `Cookie:` request header.
// Empty when: header over the size cap, any control character (other than
// HTAB), no `sid`, more than one `sid` pair (ambiguous: cookie tossing), or
// a value that is not 32 lowercase hex characters. Name match is exact
// (case-sensitive); pairs without '=' are skipped.
std::optional<Token> parse_sid(std::string_view cookie_header);

}  // namespace e4m::auth
