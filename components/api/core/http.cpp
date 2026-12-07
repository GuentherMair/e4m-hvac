#include "e4m/api/http.hpp"

namespace e4m::api {
namespace {

bool is_ows(char c) { return c == ' ' || c == '\t'; }

std::string_view trim(std::string_view s) {
  while (!s.empty() && is_ows(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_ows(s.back())) s.remove_suffix(1);
  return s;
}

char fold(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool iequals_ascii(std::string_view a, std::string_view lower) {
  if (a.size() != lower.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (fold(a[i]) != lower[i]) return false;
  }
  return true;
}

// Media type without parameters; the parameters themselves are not used.
bool media_type_is(std::string_view v, std::string_view lower) {
  const size_t semi = v.find(';');
  if (semi != std::string_view::npos) v = v.substr(0, semi);
  return iequals_ascii(trim(v), lower);
}

}  // namespace

bool header_is_one(std::string_view v) { return trim(v) == "1"; }

bool is_json_content_type(std::string_view v) {
  return media_type_is(v, "application/json");
}

bool is_octet_content_type(std::string_view v) {
  return media_type_is(v, "application/octet-stream");
}

ParsedLength parse_content_length(std::string_view v) {
  ParsedLength r;
  if (v.empty()) return r;
  r.state = Length::Valid;
  for (char c : v) {
    if (c < '0' || c > '9') return ParsedLength{Length::Invalid, 0};
    const uint64_t d = static_cast<uint64_t>(c - '0');
    if (r.value > (UINT64_MAX - d) / 10) {
      r.value = UINT64_MAX;  // saturate, keep validating the rest
    } else if (r.value != UINT64_MAX) {
      r.value = r.value * 10 + d;
    }
  }
  return r;
}

bool path_is_clean(std::string_view path) {
  if (path.empty() || path.size() > kMaxPathLen || path.front() != '/') {
    return false;
  }
  for (char c : path) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u >= 0x7F) return false;
    if (c == '%' || c == '\\' || c == '?' || c == '#') return false;
  }
  if (path == "/") return true;
  size_t start = 1;
  while (start <= path.size()) {
    size_t end = path.find('/', start);
    if (end == std::string_view::npos) end = path.size();
    const std::string_view seg = path.substr(start, end - start);
    const bool last = end == path.size();
    if (seg.empty() && !last) return false;
    if (seg == "." || seg == "..") return false;
    start = end + 1;
  }
  return true;
}

bool is_api_path(std::string_view path) {
  return path == "/api" || path.substr(0, 5) == "/api/";
}

}  // namespace e4m::api
