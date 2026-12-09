#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// Outdoor temperature from an MQTT payload or a REST body. Pure.
namespace e4m::outdoor {

constexpr float kMinC = -50.0f;
constexpr float kMaxC = 60.0f;
constexpr size_t kMaxPayload = 2048;

enum class ParseError : uint8_t {
  None,
  TooLarge,   // more than kMaxPayload bytes
  Json,       // not parsable (syntax, duplicate key, too many tokens, ...)
  Missing,    // the path leads nowhere (or is malformed)
  NotNumber,  // found, but not a JSON number
  Range,      // outside kMinC..kMaxC after conversion to Celsius
};

struct Parse {
  ParseError error = ParseError::None;
  float value_c = 0.0f;  // only meaningful when error == None
};

// `path` as in json::find_path; empty means the payload is a bare number.
// The number is Fahrenheit when `fahrenheit` is set.
Parse parse_temperature(std::string_view payload, std::string_view path,
                        bool fahrenheit);

const char* error_text(ParseError e);

}  // namespace e4m::outdoor
