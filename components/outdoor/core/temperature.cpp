#include "e4m/outdoor/temperature.hpp"

#include <cmath>

#include "e4m/json/json.hpp"
#include "e4m/json/path.hpp"
#include "e4m/units/convert.hpp"

namespace e4m::outdoor {
namespace {

constexpr json::ParseLimits kLimits{64, 6, kMaxPayload};

}  // namespace

Parse parse_temperature(std::string_view payload, std::string_view path,
                        bool fahrenheit) {
  Parse out;
  if (payload.size() > kMaxPayload) {
    out.error = ParseError::TooLarge;
    return out;
  }
  json::BasicDocument<64> doc;
  if (!doc.parse(payload, kLimits).ok()) {
    out.error = ParseError::Json;
    return out;
  }
  if (!json::path_valid(path)) {
    out.error = ParseError::Missing;
    return out;
  }
  const json::Value v = json::find_path(doc.root(), path);
  if (!v.valid()) {
    out.error = ParseError::Missing;
    return out;
  }
  const std::optional<double> d = v.is_number() ? v.as_double() : std::nullopt;
  if (!d || !std::isfinite(*d)) {
    out.error = ParseError::NotNumber;
    return out;
  }
  const float raw = static_cast<float>(*d);
  const float c = fahrenheit ? units::fahrenheit_to_celsius(raw) : raw;
  if (!std::isfinite(c) || c < kMinC - 0.0005f || c > kMaxC + 0.0005f) {
    out.error = ParseError::Range;
    return out;
  }
  out.value_c = c;
  return out;
}

const char* error_text(ParseError e) {
  switch (e) {
    case ParseError::None: return "ok";
    case ParseError::TooLarge: return "too large";
    case ParseError::Json: return "not json";
    case ParseError::Missing: return "no such value";
    case ParseError::NotNumber: return "not a number";
    case ParseError::Range: return "out of range";
  }
  return "?";
}

}  // namespace e4m::outdoor
