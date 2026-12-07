#include "e4m/cn105/maps.hpp"

namespace e4m::cn105 {

namespace {

constexpr int kExtWireOffset = 128;
constexpr int kExtWireMin =
    static_cast<int>(kExtSetpointMinC * 2) + kExtWireOffset;
constexpr int kExtWireMax =
    static_cast<int>(kExtSetpointMaxC * 2) + kExtWireOffset;

// Nearest integer, half up, for 0 <= x < 1000. Exact in float: no x + 0.5.
int round_half_up(float x) {
  const int i = static_cast<int>(x);
  return (x - static_cast<float>(i) >= 0.5f) ? i + 1 : i;
}

float clamp(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}

}  // namespace

std::optional<float> extended_setpoint_from_wire(uint8_t wire) {
  if (wire < kExtWireMin || wire > kExtWireMax) return std::nullopt;
  return static_cast<float>(wire - kExtWireOffset) / 2.0f;
}

std::optional<uint8_t> extended_to_wire(float celsius) {
  if (!(celsius >= kExtSetpointMinC && celsius <= kExtSetpointMaxC)) {
    return std::nullopt;
  }
  const float twice = celsius * 2.0f;
  const int half = static_cast<int>(twice);
  if (static_cast<float>(half) != twice) return std::nullopt;
  return static_cast<uint8_t>(half + kExtWireOffset);
}

std::optional<float> quantize_setpoint(float celsius, bool extended) {
  if (celsius != celsius) return std::nullopt;
  if (extended) {
    const float c = clamp(celsius, kExtSetpointMinC, kExtSetpointMaxC);
    return static_cast<float>(round_half_up(c * 2.0f)) / 2.0f;
  }
  const float c = clamp(celsius, kLegacySetpointMinC, kLegacySetpointMaxC);
  return static_cast<float>(round_half_up(c));
}

std::optional<float> quantize_remote_temp(float celsius) {
  if (celsius != celsius) return std::nullopt;
  const float c = clamp(celsius, kRemoteTempMinC, kRemoteTempMaxC);
  return static_cast<float>(round_half_up(c * 2.0f)) / 2.0f;
}

}  // namespace e4m::cn105
