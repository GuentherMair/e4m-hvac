#include "e4m/auth/cookie.hpp"

#include <cstring>

namespace e4m::auth {
namespace {

constexpr std::string_view kAttrs = "; HttpOnly; SameSite=Strict; Path=/";
constexpr std::string_view kClearTail = "; Max-Age=0";

bool is_blank(char c) { return c == ' ' || c == '\t'; }

std::string_view trim(std::string_view s) {
  while (!s.empty() && is_blank(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_blank(s.back())) s.remove_suffix(1);
  return s;
}

bool has_control_char(std::string_view s) {
  for (char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if ((c < 0x20 && c != '\t') || c == 0x7F) return true;
  }
  return false;
}

void append(CookieLine& out, std::string_view s) {
  std::memcpy(out.buf.data() + out.len, s.data(), s.size());
  out.len += s.size();
}

}  // namespace

std::optional<CookieLine> build_set_cookie(std::string_view token) {
  if (!is_valid_token_format(token)) return std::nullopt;
  CookieLine out;
  append(out, "sid=");
  append(out, token);
  append(out, kAttrs);
  return out;
}

CookieLine build_clear_cookie() {
  CookieLine out;
  append(out, "sid=");
  append(out, kAttrs);
  append(out, kClearTail);
  return out;
}

std::optional<Token> parse_sid(std::string_view header) {
  if (header.size() > kMaxCookieHeaderLen || has_control_char(header)) {
    return std::nullopt;
  }
  int seen = 0;
  std::string_view value;
  while (!header.empty()) {
    const size_t semi = header.find(';');
    std::string_view pair = header.substr(0, semi);
    header = semi == std::string_view::npos ? std::string_view{}
                                            : header.substr(semi + 1);
    const size_t eq = pair.find('=');
    if (eq == std::string_view::npos) continue;
    if (trim(pair.substr(0, eq)) != "sid") continue;
    ++seen;
    value = trim(pair.substr(eq + 1));
  }
  if (seen != 1 || !is_valid_token_format(value)) return std::nullopt;
  Token tok;
  std::memcpy(tok.chars.data(), value.data(), kTokenLen);
  return tok;
}

}  // namespace e4m::auth
