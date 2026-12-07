#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/api/errors.hpp"
#include "e4m/auth/authorize.hpp"
#include "e4m/auth/cookie.hpp"
#include "e4m/json/json.hpp"

// ENGINE: transport-neutral request/response values.
namespace e4m::api {

using Method = auth::Method;
using Interface = auth::Interface;
using AuthClass = auth::AuthClass;

constexpr size_t kMaxBodyBytes = 4096;
// Login and setup need no session. Their longest legal spelling (every
// character \u-escaped) is about 1.2 KB.
constexpr size_t kPublicBodyMaxBytes = 1536;
constexpr size_t kMaxPathLen = 256;
constexpr size_t kMaxQueryLen = 128;
// Largest reply: /api/state, scan list, log chunk.
constexpr size_t kResponseBodyMax = 4096;

// What the glue hands over. Every header is the raw value as received (the
// first one if repeated); empty means absent. Nothing is decoded here.
struct Request {
  Method method = Method::Other;
  std::string_view path;  // without query, undecoded
  std::string_view query;  // without '?'
  std::string_view cookie;
  std::string_view x_e4m;
  std::string_view content_type;
  std::string_view content_length;
  std::string_view body;  // at most kMaxBodyBytes; OTA bodies are streamed
  Interface iface = Interface::Sta;
  std::string_view peer;  // source address as text; empty if unknown
};

enum class ContentType : uint8_t { None, Json };
enum class CacheControl : uint8_t { NoStore, NoCache };

// Fixed capacity reply, no heap. status == 0 means "not answered yet".
struct Response {
  uint16_t status = 0;
  ContentType content_type = ContentType::None;
  CacheControl cache = CacheControl::NoStore;
  std::string_view location;  // static text
  std::string_view allow;     // static text
  uint32_t retry_after_s = 0;  // 0 = no header
  auth::CookieLine set_cookie;  // len 0 = no header
  size_t body_len = 0;
  std::string_view error;        // code of an error reply, static
  std::string_view error_field;  // its field name, static
  std::array<char, kResponseBodyMax> body_buf;

  Response() { reset(); }
  void reset() {
    status = 0;
    content_type = ContentType::None;
    cache = CacheControl::NoStore;
    location = {};
    allow = {};
    retry_after_s = 0;
    set_cookie = auth::CookieLine{};
    body_len = 0;
    error = {};
    error_field = {};
    body_buf[0] = '\0';
  }
  std::string_view body() const { return {body_buf.data(), body_len}; }
  json::Writer json_writer() {
    return json::Writer(body_buf.data(), body_buf.size());
  }
};

// Raw-header helpers; all strict and allocation free.
bool header_is_one(std::string_view v);  // `X-E4M: 1` (OWS trimmed)
bool is_json_content_type(std::string_view v);
bool is_octet_content_type(std::string_view v);

enum class Length : uint8_t { Absent, Valid, Invalid };
struct ParsedLength {
  Length state = Length::Absent;
  uint64_t value = 0;  // saturates at UINT64_MAX
};
// Digits only (no sign, no spaces); a huge value saturates, never wraps.
ParsedLength parse_content_length(std::string_view v);

// Printable ASCII, begins with '/', no '%', '\\', '?', '#', no ".." or empty
// segment, at most kMaxPathLen.
bool path_is_clean(std::string_view path);
bool is_api_path(std::string_view path);  // "/api" or "/api/..."

}  // namespace e4m::api
