#pragma once

#include <cstdint>
#include <optional>

#include "e4m/bus.hpp"
#include "e4m/events.hpp"

// Types and events of this firmware. Pure; owned centrally: components must
// not edit this file, report needed changes instead.
namespace e4m {

// The settings groups of this firmware.
inline constexpr ConfigGroup kUnitGroup = product_group(0);
inline constexpr ConfigGroup kEnvGroup = product_group(1);

enum class Power : uint8_t { Off, On };
enum class Mode : uint8_t { Auto, Cool, Dry, Fan, Heat };
enum class Fan : uint8_t { Auto, Quiet, L1, L2, L3, L4 };
enum class Vane : uint8_t { Auto, P1, P2, P3, P4, P5, Swing };
// Wire symbols: << < | > >> <> SWING
enum class WideVane : uint8_t { LL, L, C, R, RR, Split, Swing };

// Accepted external room temperature; anything outside is rejected.
constexpr float kRemoteTempMinC = 10.0f;
constexpr float kRemoteTempMaxC = 41.0f;

// What the unit reports. Temperatures in Celsius, 0.5 resolution.
struct HvacSettings {
  Power power = Power::Off;
  Mode mode = Mode::Auto;
  float setpoint_c = 22.0f;
  Fan fan = Fan::Auto;
  Vane vane = Vane::Auto;
  WideVane wide_vane = WideVane::C;
  bool isee = false;  // read-only
};

// A partial change request: absent field = leave unchanged.
struct SettingsPatch {
  std::optional<Power> power;
  std::optional<Mode> mode;
  std::optional<float> setpoint_c;
  std::optional<Fan> fan;
  std::optional<Vane> vane;
  std::optional<WideVane> wide_vane;
  bool empty() const {
    return !power && !mode && !setpoint_c && !fan && !vane && !wide_vane;
  }
};

struct HvacStatus {
  float room_temp_c = kNaN;
  bool operating = false;
  uint8_t compressor_hz = 0;
  bool remote_active = false;
};

// Operating limits derived from the `unit` settings group.
struct Limits {
  uint8_t min_c = 16;
  uint8_t max_c = 31;
  float step = 1.0f;          // 1.0 or 0.5
  bool heat_supported = true;
  bool extended = false;      // unit reported the 0.5 C encoding
};

enum class CmdReason : uint8_t {
  None, Range, Unsupported, Invalid, Link, Timeout, Mismatch, Busy
};

enum class SensorKind : uint8_t { None, Bme688, Env4 };

// Where the outdoor temperature for the ventilate flag comes from.
enum class OutdoorSource : uint8_t { None, Mqtt, Rest };

// Why humidity does or does not switch `ventilate` right now (sensors core).
enum class RhGate : uint8_t {
  Unknown,   // no usable climate data
  Active,    // humidity switches the flag
  NoSource,  // no outdoor source and no winter months set
  NoValue,   // outdoor source set, but no fresh value
  Warm,      // outdoor air is not below the room's dew point
  Summer,    // winter months set, but we are not in them
  NoClock    // winter months set, but the clock is not set
};

// Measured, BSEC2 and derived values. NaN / 0xFF = not available.
struct EnvReading {
  float t_c = kNaN;
  float rh_pct = kNaN;
  float p_pa = kNaN;
  float gas_ohm = kNaN;
  float iaq = kNaN;
  float static_iaq = kNaN;
  float co2eq_ppm = kNaN;
  float bvoc_ppm = kNaN;
  float gas_pct = kNaN;
  float dew_point_c = kNaN;
  float abs_humidity_gm3 = kNaN;
  // Outdoor temperature in use for the ventilate flag; NaN = none or stale.
  float outdoor_c = kNaN;
  uint8_t iaq_accuracy = 0xFF;
  bool valid_climate = false;
  bool valid_iaq = false;
  // Ventilation/humidifier demand with hysteresis (sensors core).
  // -1 unknown (omit), 0 off, 1 on.
  int8_t ventilate = -1;
  int8_t humidify = -1;
  RhGate rh_gate = RhGate::Unknown;
  uint64_t at_us = 0;
};

enum class PacketDir : uint8_t { Tx, Rx };

enum class HvacEvent : int32_t { Link, Settings, Status, CmdResult, Packet };
enum class CmdEvent : int32_t { HvacSet, RemoteTemp, OutdoorTemp };
enum class SensorEvent : int32_t { Present, Reading };

struct HvacLink { bool connected; };
struct HvacSettingsEvt { HvacSettings settings; };
struct HvacStatusEvt { HvacStatus status; };
struct HvacCmdResult {
  uint32_t cmd_id;
  CmdResult result;
  CmdReason reason;
};
struct HvacPacket {
  PacketDir dir;
  uint8_t len;  // <= 32
  uint8_t data[32];
  uint64_t t_us;
};

struct HvacSetCmd {
  uint32_t cmd_id;
  CmdOrigin origin;
  SettingsPatch patch;
};
struct RemoteTempCmd {
  CmdOrigin origin;
  bool clear;       // true: revert to the unit's own sensor
  float value_c;    // ignored when clear
};

// One outdoor temperature from the MQTT bridge or the REST poller. The
// sensors owner uses it only while `source` is the configured one.
struct OutdoorTempCmd {
  OutdoorSource source;
  float value_c;
};

struct SensorPresent { bool present; SensorKind kind; };
struct SensorReading { EnvReading reading; };

static_assert(is_event_payload_v<HvacLink>);
static_assert(is_event_payload_v<HvacSettingsEvt>);
static_assert(is_event_payload_v<HvacStatusEvt>);
static_assert(is_event_payload_v<HvacCmdResult>);
static_assert(is_event_payload_v<HvacPacket>);
static_assert(is_event_payload_v<HvacSetCmd>);
static_assert(is_event_payload_v<RemoteTempCmd>);
static_assert(is_event_payload_v<OutdoorTempCmd>);
static_assert(is_event_payload_v<SensorPresent>);
static_assert(is_event_payload_v<SensorReading>);

namespace bus {
template <> constexpr Base base_of<HvacEvent>() { return Base::Product0; }
template <> constexpr Base base_of<CmdEvent>() { return Base::Product1; }
template <> constexpr Base base_of<SensorEvent>() { return Base::Product2; }
}  // namespace bus

}  // namespace e4m
