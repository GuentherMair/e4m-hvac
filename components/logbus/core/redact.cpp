#include "e4m/logbus/redact.hpp"

#include <cstddef>

#include "e4m/logbus/entry.hpp"

namespace e4m::logbus {
namespace {

constexpr const char* kSecretWords[] = {
    "pass", "passwd", "password", "psk", "secret",
    "token", "key", "sid", "authorization", "cookie",
};

bool is_separator(char c) {
  return c == '_' || c == '-' || c == '.' || c == '/';
}

bool is_key_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || is_separator(c);
}

bool is_blank(char c) { return c == ' ' || c == '\t'; }

bool is_value_end(char c) {
  return is_blank(c) || c == '\r' || c == '\n' || c == '&' || c == ',' ||
         c == '"';
}

char lower(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// True when segment s[0..n) equals the NUL-terminated word, ignoring case.
bool segment_is(const char* s, std::size_t n, const char* word) {
  for (std::size_t i = 0; i < n; ++i) {
    if (word[i] == '\0' || lower(s[i]) != word[i]) return false;
  }
  return word[n] == '\0';
}

// Any segment of a key naming a secret counts.
bool has_secret_segment(const char* s, std::size_t n) {
  std::size_t start = 0;
  for (std::size_t i = 0; i <= n; ++i) {
    if (i < n && !is_separator(s[i])) continue;
    for (const char* word : kSecretWords) {
      if (segment_is(s + start, i - start, word)) return true;
    }
    start = i + 1;
  }
  return false;
}

// Last segment is "authorization" or "cookie": a header name.
bool is_header_key(const char* s, std::size_t n) {
  std::size_t start = 0;
  for (std::size_t i = 0; i < n; ++i) {
    if (is_separator(s[i])) start = i + 1;
  }
  return segment_is(s + start, n - start, "authorization") ||
         segment_is(s + start, n - start, "cookie");
}

void mask(char* s, std::size_t n) {
  for (std::size_t i = 0; i < n; ++i) s[i] = '*';
}

std::size_t skip_blanks(const char* s, std::size_t len, std::size_t k) {
  while (k < len && is_blank(s[k])) ++k;
  return k;
}

// Handles the text after a key token [b, e). Returns the next scan index,
// which is always > b.
std::size_t mask_after_key(char* s, std::size_t len, std::size_t b,
                           std::size_t e) {
  std::size_t k = e;
  if (k < len && s[k] == '"') ++k;
  k = skip_blanks(s, len, k);
  if (k >= len || (s[k] != '=' && s[k] != ':')) return e;
  const bool colon = s[k] == ':';
  k = skip_blanks(s, len, k + 1);

  if (!has_secret_segment(s + b, e - b)) return e;

  if (k < len && s[k] == '"') {
    // Quoted value: runs to the closing quote, honouring backslash escapes.
    const std::size_t v = k + 1;
    std::size_t end = v;
    while (end < len && s[end] != '"') {
      end += (s[end] == '\\' && end + 1 < len) ? 2 : 1;
    }
    mask(s + v, end - v);
    return end;
  }
  if (colon && is_header_key(s + b, e - b)) {
    mask(s + k, len - k);
    return len;
  }
  std::size_t end = k;
  while (end < len && !is_value_end(s[end])) ++end;
  mask(s + k, end - k);
  return end;
}

}  // namespace

void redact(char* line, std::size_t len) {
  std::size_t i = 0;
  while (i < len) {
    const bool token_start = is_key_char(line[i]) &&
                             (i == 0 || !is_key_char(line[i - 1]));
    if (!token_start) {
      ++i;
      continue;
    }
    std::size_t e = i;
    while (e < len && is_key_char(line[e])) ++e;
    i = mask_after_key(line, len, i, e);
  }
}

std::size_t prepare_line(std::string_view in, char* out) {
  constexpr std::size_t kMarker = 3;
  const bool truncated = in.size() > kMaxLineChars;
  const std::size_t keep =
      truncated ? kMaxLineChars - kMarker : in.size();
  for (std::size_t i = 0; i < keep; ++i) out[i] = in[i];
  if (!truncated) {
    redact(out, keep);
    return keep;
  }
  // Redact after the marker so a second pass sees the same text.
  for (std::size_t i = 0; i < kMarker; ++i) out[keep + i] = '.';
  redact(out, kMaxLineChars);
  return kMaxLineChars;
}

}  // namespace e4m::logbus
