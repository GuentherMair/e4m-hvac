#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/settings/device_context.hpp"
#include "e4m/settings/fixed_string.hpp"
#include "e4m/settings/result.hpp"
#include "e4m/settings/rules.hpp"
#include "e4m/product_events.hpp"

// PRODUCT group (sensor calibration and demand thresholds).
namespace e4m::settings {

struct EnvSettings {
  float temp_offset_c = 0.0f;  // -10..+10 in 0.1 steps
  int16_t altitude_m = 0;      // -500..5000
  // Demand flags: ventilate off < on, humidify on < off.
  uint16_t vent_iaq_on = 150;     // 50..400
  uint16_t vent_iaq_off = 100;    // 25..350
  uint8_t vent_rh_on = 60;        // 50..90
  uint8_t vent_rh_off = 53;       // 40..85
  uint8_t humid_rh_on = 37;       // 15..50
  uint8_t humid_rh_off = 44;      // 20..60
  uint16_t demand_dwell_s = 900;  // 0..3600
  // What lets humidity switch `ventilate`: an outdoor temperature (MQTT or
  // REST), else the winter months, else nothing. IAQ always can.
  OutdoorSource out_src = OutdoorSource::None;
  FixedString<kOutTopicMax> out_topic;  // MQTT: topic to subscribe to
  FixedString<kUrlMax> out_url;         // REST: http(s) URL to GET
  FixedString<kJsonPathMax> out_path{".temperature"};  // "" = bare number
  uint16_t out_poll_min = 10;      // REST: 1..1440
  uint16_t out_max_age_min = 120;  // 0..1440, 0 = never stale
  uint8_t wall_factor_pct = 70;    // 50..95
  bool season_on = false;
  uint8_t winter_from = 11;  // 1..12; from > to wraps over New Year
  uint8_t winter_to = 3;     // 1..12
  uint16_t interval_s = 30;  // 10..300, MQTT env/state at least this often

  friend bool operator==(const EnvSettings& a, const EnvSettings& b) {
    return a.temp_offset_c == b.temp_offset_c &&
           a.altitude_m == b.altitude_m && a.vent_iaq_on == b.vent_iaq_on &&
           a.vent_iaq_off == b.vent_iaq_off && a.vent_rh_on == b.vent_rh_on &&
           a.vent_rh_off == b.vent_rh_off && a.humid_rh_on == b.humid_rh_on &&
           a.humid_rh_off == b.humid_rh_off &&
           a.demand_dwell_s == b.demand_dwell_s && a.out_src == b.out_src &&
           a.out_topic == b.out_topic && a.out_url == b.out_url &&
           a.out_path == b.out_path && a.out_poll_min == b.out_poll_min &&
           a.out_max_age_min == b.out_max_age_min &&
           a.wall_factor_pct == b.wall_factor_pct &&
           a.season_on == b.season_on && a.winter_from == b.winter_from &&
           a.winter_to == b.winter_to &&
           a.interval_s == b.interval_s;
  }
};

struct EnvPatch {
  std::optional<float> temp_offset_c;
  std::optional<int32_t> altitude_m;
  std::optional<int32_t> vent_iaq_on;
  std::optional<int32_t> vent_iaq_off;
  std::optional<int32_t> vent_rh_on;
  std::optional<int32_t> vent_rh_off;
  std::optional<int32_t> humid_rh_on;
  std::optional<int32_t> humid_rh_off;
  std::optional<int32_t> demand_dwell_s;
  std::optional<int32_t> out_src;  // OutdoorSource as a number
  std::optional<std::string_view> out_topic;
  std::optional<std::string_view> out_url;
  std::optional<std::string_view> out_path;
  std::optional<int32_t> out_poll_min;
  std::optional<int32_t> out_max_age_min;
  std::optional<int32_t> wall_factor_pct;
  std::optional<bool> season_on;
  std::optional<int32_t> winter_from;
  std::optional<int32_t> winter_to;
  std::optional<int32_t> interval_s;
};

using EnvPublic = EnvSettings;  // no secrets in this group
inline EnvPublic public_view(const EnvSettings& v) { return v; }

// The offset is stored as whole tenths, so it round-trips exactly. Version 1
// held offset and altitude only, version 2 added the demand thresholds,
// version 4 the publish interval; all load with the defaults for what they lack.
struct EnvCodec {
  using Value = EnvSettings;
  using Patch = EnvPatch;
  using Public = EnvPublic;
  static constexpr ConfigGroup kGroup = kEnvGroup;
  static constexpr const char* kKey = "env";
  static constexpr uint8_t kVersion = 4;
  static constexpr size_t kMaxPayload = 14 + 1 + (1 + kOutTopicMax) +
                                        (1 + kUrlMax) + (1 + kJsonPathMax) +
                                        2 + 2 + 1 + 1 + 1 + 1 + 2;

  static Value defaults(const DeviceContext&);
  static void validate(const Value& current, const Patch& patch, Errors& errs);
  static Value apply(const Value& current, const Patch& patch);
  static size_t serialize(const Value& v, uint8_t* out, size_t cap);
  static bool deserialize(uint8_t version, const uint8_t* p, size_t n,
                          Value& out);
  static Public public_view(const Value& v) { return v; }
};

}  // namespace e4m::settings
