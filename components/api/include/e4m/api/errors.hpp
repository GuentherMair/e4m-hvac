#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/settings/result.hpp"

// ENGINE: the closed table of REST error codes (docs/spec/rest-api.md).
namespace e4m::api {

enum class Err : uint8_t {
  Json,       // 400 unparsable body or wrong content type
  Invalid,    // 400 wrong type, unknown token, missing field
  Range,      // 400
  Length,     // 400
  Format,     // 400
  Cross,      // 400
  Auth,       // 401
  Csrf,       // 403
  Forbidden,  // 403
  NotFound,   // 404
  Method,     // 405
  Busy,       // 409
  Link,       // 409
  TooLarge,   // 413
  Locked,     // 429
  Internal,   // 500 safety net, never a normal outcome
  NotReady,   // 503
  Image,      // 400 firmware image rejected
};

struct ErrInfo {
  uint16_t status;
  std::string_view code;
};

constexpr ErrInfo info(Err e) {
  switch (e) {
    case Err::Json: return {400, "json"};
    case Err::Invalid: return {400, "invalid"};
    case Err::Range: return {400, "range"};
    case Err::Length: return {400, "length"};
    case Err::Format: return {400, "format"};
    case Err::Cross: return {400, "cross"};
    case Err::Auth: return {401, "auth"};
    case Err::Csrf: return {403, "csrf"};
    case Err::Forbidden: return {403, "forbidden"};
    case Err::NotFound: return {404, "not_found"};
    case Err::Method: return {405, "method"};
    case Err::Busy: return {409, "busy"};
    case Err::Link: return {409, "link"};
    case Err::TooLarge: return {413, "too_large"};
    case Err::Locked: return {429, "locked"};
    case Err::Internal: return {500, "internal"};
    case Err::NotReady: return {503, "not_ready"};
    case Err::Image: return {400, "image"};
  }
  return {500, "internal"};
}

constexpr size_t kErrCount = 18;

constexpr std::array<Err, kErrCount> kAllErrors = {
    Err::Json,     Err::Invalid,   Err::Range,    Err::Length,
    Err::Format,   Err::Cross,     Err::Auth,     Err::Csrf,
    Err::Forbidden, Err::NotFound, Err::Method,   Err::Busy,
    Err::Link,     Err::TooLarge,  Err::Locked,   Err::Internal,
    Err::NotReady, Err::Image};

// `required` has no REST code: a missing value is an invalid one.
constexpr Err from_settings(settings::ErrorCode c) {
  switch (c) {
    case settings::ErrorCode::Range: return Err::Range;
    case settings::ErrorCode::Format: return Err::Format;
    case settings::ErrorCode::Length: return Err::Length;
    case settings::ErrorCode::Required: return Err::Invalid;
    case settings::ErrorCode::Cross: return Err::Cross;
  }
  return Err::Invalid;
}

}  // namespace e4m::api
