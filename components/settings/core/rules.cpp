#include "e4m/settings/rules.hpp"

#include "e4m/json/path.hpp"

namespace e4m::settings {
namespace {

constexpr std::string_view kPlaceholder = "{host}";

bool is_lower_alnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool is_level_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}

bool is_control(char c) {
  const auto u = static_cast<unsigned char>(c);
  return u < 0x20 || u == 0x7F;
}

// Validates levels and counts placeholders; no placeholder when !allow.
bool topic_shape_ok(std::string_view s, bool allow_placeholder) {
  bool level_empty = true;
  int placeholders = 0;
  for (size_t i = 0; i < s.size();) {
    const char c = s[i];
    if (c == '/') {
      if (level_empty) return false;
      level_empty = true;
      ++i;
    } else if (c == '{') {
      const bool is_placeholder =
          s.substr(i, kPlaceholder.size()) == kPlaceholder;
      if (!allow_placeholder || !is_placeholder || ++placeholders > 1) {
        return false;
      }
      level_empty = false;
      i += kPlaceholder.size();
    } else if (is_level_char(c)) {
      level_empty = false;
      ++i;
    } else {
      return false;
    }
  }
  return !level_empty;
}

}  // namespace

Check check_hostname(std::string_view s) {
  if (s.empty()) return ErrorCode::Required;
  if (s.size() > kHostnameMax) return ErrorCode::Length;
  for (char c : s) {
    if (!is_lower_alnum(c) && c != '-') return ErrorCode::Format;
  }
  if (s.front() == '-' || s.back() == '-') return ErrorCode::Format;
  return std::nullopt;
}

Check check_base_topic(std::string_view s) {
  if (s.empty()) return ErrorCode::Required;
  if (s.size() > kBaseTopicMax) return ErrorCode::Length;
  if (!topic_shape_ok(s, true)) return ErrorCode::Format;
  return std::nullopt;
}

Check check_topic_safe(std::string_view s, size_t max) {
  if (s.empty()) return ErrorCode::Required;
  if (s.size() > max) return ErrorCode::Length;
  if (!topic_shape_ok(s, false)) return ErrorCode::Format;
  return std::nullopt;
}

Check check_subscribe_topic(std::string_view s, size_t max) {
  if (s.empty()) return std::nullopt;
  if (s.size() > max) return ErrorCode::Length;
  if (s.front() == '$' || s.back() == '/') return ErrorCode::Format;
  bool after_slash = false;
  for (char c : s) {
    if (is_control(c) || c == '+' || c == '#') return ErrorCode::Format;
    if (c == '/' && after_slash) return ErrorCode::Format;
    after_slash = c == '/';
  }
  return std::nullopt;
}

Check check_http_url(std::string_view s, size_t max) {
  if (s.empty()) return std::nullopt;
  if (s.size() > max) return ErrorCode::Length;
  for (char c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u >= 0x7F) return ErrorCode::Format;
  }
  std::string_view rest;
  if (s.substr(0, 7) == "http://") {
    rest = s.substr(7);
  } else if (s.substr(0, 8) == "https://") {
    rest = s.substr(8);
  } else {
    return ErrorCode::Format;
  }
  if (rest.empty() || rest[0] == '/' || rest[0] == '?' || rest[0] == '#') {
    return ErrorCode::Format;
  }
  return std::nullopt;
}

Check check_json_path(std::string_view s, size_t max) {
  if (s.size() > max) return ErrorCode::Length;
  if (!json::path_valid(s)) return ErrorCode::Format;
  return std::nullopt;
}

Check check_host(std::string_view s, size_t max) {
  if (s.size() > max) return ErrorCode::Length;
  for (char c : s) {
    if (!is_level_char(c)) return ErrorCode::Format;
  }
  return std::nullopt;
}

Check check_text(std::string_view s, size_t max) {
  if (s.size() > max) return ErrorCode::Length;
  for (char c : s) {
    if (is_control(c)) return ErrorCode::Format;
  }
  return std::nullopt;
}

Check check_psk(std::string_view s) {
  if (s.empty()) return std::nullopt;
  if (s.size() < kPskMin || s.size() > kPskMax) return ErrorCode::Length;
  for (char c : s) {
    if (c < 0x20 || c > 0x7E) return ErrorCode::Format;
  }
  return std::nullopt;
}

bool expand_base_topic(std::string_view tmpl, std::string_view hostname,
                       ExpandedTopic& out) {
  char buf[kExpandedTopicMax];
  size_t n = 0;
  for (size_t i = 0; i < tmpl.size();) {
    std::string_view piece;
    if (tmpl.substr(i, kPlaceholder.size()) == kPlaceholder) {
      piece = hostname;
      i += kPlaceholder.size();
    } else {
      piece = tmpl.substr(i, 1);
      ++i;
    }
    if (n + piece.size() > sizeof buf) return false;
    for (char c : piece) buf[n++] = c;
  }
  return out.set(std::string_view(buf, n));
}

Hostname default_hostname(const std::array<uint8_t, 6>& mac) {
  static constexpr char kHex[] = "0123456789abcdef";
  char buf[5 + 6];
  std::memcpy(buf, "hvac-", 5);
  for (size_t i = 0; i < 3; ++i) {
    const uint8_t b = mac[3 + i];
    buf[5 + 2 * i] = kHex[b >> 4];
    buf[6 + 2 * i] = kHex[b & 0x0F];
  }
  return Hostname(std::string_view(buf, sizeof buf));
}

}  // namespace e4m::settings
