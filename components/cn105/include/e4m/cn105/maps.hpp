#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "e4m/product_events.hpp"

namespace e4m::cn105 {

// Decode only; timers are out of scope for control.
enum class TimerMode : uint8_t { None, Off, On, Both };

template <typename V>
struct Entry {
  V value;
  uint8_t wire;
};

// One table per type: tests and both lookup directions use the same data.
inline constexpr std::array<Entry<Power>, 2> kPowerMap{{
    {Power::Off, 0x00},
    {Power::On, 0x01},
}};

// The iSee offset (+0x08) is handled by the settings decoder, not here.
inline constexpr std::array<Entry<Mode>, 5> kModeMap{{
    {Mode::Heat, 0x01},
    {Mode::Dry, 0x02},
    {Mode::Cool, 0x03},
    {Mode::Fan, 0x07},
    {Mode::Auto, 0x08},
}};

inline constexpr std::array<Entry<Fan>, 6> kFanMap{{
    {Fan::Auto, 0x00},
    {Fan::Quiet, 0x01},
    {Fan::L1, 0x02},
    {Fan::L2, 0x03},
    {Fan::L3, 0x05},
    {Fan::L4, 0x06},
}};

inline constexpr std::array<Entry<Vane>, 7> kVaneMap{{
    {Vane::Auto, 0x00},
    {Vane::P1, 0x01},
    {Vane::P2, 0x02},
    {Vane::P3, 0x03},
    {Vane::P4, 0x04},
    {Vane::P5, 0x05},
    {Vane::Swing, 0x07},
}};

// Low nibble only; 0x80 is the adjustment flag.
inline constexpr std::array<Entry<WideVane>, 7> kWideVaneMap{{
    {WideVane::LL, 0x01},
    {WideVane::L, 0x02},
    {WideVane::C, 0x03},
    {WideVane::R, 0x04},
    {WideVane::RR, 0x05},
    {WideVane::Split, 0x08},
    {WideVane::Swing, 0x0C},
}};

inline constexpr std::array<Entry<TimerMode>, 4> kTimerModeMap{{
    {TimerMode::None, 0x00},
    {TimerMode::Off, 0x01},
    {TimerMode::On, 0x02},
    {TimerMode::Both, 0x03},
}};

// Legacy setpoint: whole degrees C, wire = 31 - C.
constexpr size_t kLegacySetpointCount = 16;
constexpr std::array<Entry<uint8_t>, kLegacySetpointCount>
make_legacy_setpoint_map() {
  std::array<Entry<uint8_t>, kLegacySetpointCount> t{};
  for (size_t i = 0; i < t.size(); ++i) {
    t[i] = {static_cast<uint8_t>(31 - i), static_cast<uint8_t>(i)};
  }
  return t;
}
inline constexpr std::array<Entry<uint8_t>, kLegacySetpointCount>
    kLegacySetpointMap = make_legacy_setpoint_map();

template <typename E>
struct MapOf;
template <>
struct MapOf<Power> {
  static constexpr const auto& table = kPowerMap;
};
template <>
struct MapOf<Mode> {
  static constexpr const auto& table = kModeMap;
};
template <>
struct MapOf<Fan> {
  static constexpr const auto& table = kFanMap;
};
template <>
struct MapOf<Vane> {
  static constexpr const auto& table = kVaneMap;
};
template <>
struct MapOf<WideVane> {
  static constexpr const auto& table = kWideVaneMap;
};
template <>
struct MapOf<TimerMode> {
  static constexpr const auto& table = kTimerModeMap;
};

// An unmapped byte gives nullopt, never the first entry.
template <typename E>
constexpr std::optional<E> from_wire(uint8_t wire) {
  for (const auto& e : MapOf<E>::table) {
    if (e.wire == wire) return e.value;
  }
  return std::nullopt;
}

// nullopt for an enum value outside the table (e.g. a bad cast).
template <typename E>
constexpr std::optional<uint8_t> to_wire(E value) {
  for (const auto& e : MapOf<E>::table) {
    if (e.value == value) return e.wire;
  }
  return std::nullopt;
}

constexpr std::optional<uint8_t> legacy_setpoint_from_wire(uint8_t wire) {
  if (wire >= kLegacySetpointCount) return std::nullopt;
  return static_cast<uint8_t>(31 - wire);
}

// Whole degrees 16..31 only.
constexpr std::optional<uint8_t> legacy_setpoint_to_wire(int celsius) {
  if (celsius < 16 || celsius > 31) return std::nullopt;
  return static_cast<uint8_t>(31 - celsius);
}

// Extended encoding: wire = 2 * C + 128.
constexpr float kExtSetpointMinC = 10.0f;
constexpr float kExtSetpointMaxC = 31.0f;
constexpr float kLegacySetpointMinC = 16.0f;
constexpr float kLegacySetpointMaxC = 31.0f;

// Outside kExtSetpointMinC..MaxC (or wire < 128) gives nullopt.
std::optional<float> extended_setpoint_from_wire(uint8_t wire);

// Wire byte 2 * C + 128 for C on the 0.5 grid; nullopt otherwise.
std::optional<uint8_t> extended_to_wire(float celsius);

// Nearest valid setpoint the unit can hold: whole degrees 16..31 (round half
// up, not truncation) or 0.5 steps 10..31 when extended. nullopt for NaN.
std::optional<float> quantize_setpoint(float celsius, bool extended);

// Remote temperature: nearest 0.5 (half up), nullopt for NaN. Clamps to
// kRemoteTempMinC..MaxC as a last resort; callers reject out of range.
std::optional<float> quantize_remote_temp(float celsius);

}  // namespace e4m::cn105
