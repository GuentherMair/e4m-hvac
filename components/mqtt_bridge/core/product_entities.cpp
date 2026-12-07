#include "e4m/mqtt_bridge/product_entities.hpp"

#include "e4m/tokens.hpp"

namespace e4m::mqtt_bridge {
namespace {

using json::Writer;

enum class Avail : uint8_t { Device, DeviceAndEnv, DeviceAndUnit };

struct SensorSpec {
  Entity id;
  const char* component;
  const char* object_id;
  const char* name;
  const char* state_suffix;  // topic under the base
  const char* field;         // key inside the state document
  const char* device_class;  // nullptr = none
  const char* unit;          // nullptr = none
  bool measurement;
  bool diagnostic;
  bool enabled_by_default;
  Avail avail;
};

#define E4M_DEG "\xC2\xB0" "C"
#define E4M_CUBIC "g/m\xC2\xB3"
#define E4M_KOHM "k\xCE\xA9"

constexpr SensorSpec kSpecs[] = {
    {Entity::RoomTemp, "sensor", "room_temp", "Room temperature",
     "hvac/state", "room_temp", "temperature", E4M_DEG, true, false, true,
     Avail::DeviceAndUnit},
    {Entity::Compressor, "sensor", "compressor", "Compressor", "hvac/state",
     "compressor_hz", "frequency", "Hz", true, true, true,
     Avail::DeviceAndUnit},
    {Entity::Operating, "binary_sensor", "operating", "Operating",
     "hvac/state", "operating", "running", nullptr, false, false, true,
     Avail::DeviceAndUnit},
    {Entity::EnvTemperature, "sensor", "env_temperature", "Temperature",
     "env/state", "temperature", "temperature", E4M_DEG, true, false, true,
     Avail::DeviceAndEnv},
    {Entity::EnvHumidity, "sensor", "env_humidity", "Humidity", "env/state",
     "humidity", "humidity", "%", true, false, true, Avail::DeviceAndEnv},
    {Entity::EnvPressure, "sensor", "env_pressure", "Pressure", "env/state",
     "pressure", "pressure", "hPa", true, false, true, Avail::DeviceAndEnv},
    {Entity::EnvPressureSl, "sensor", "env_pressure_sl",
     "Sea level pressure", "env/state", "pressure_sl", "pressure", "hPa",
     true, false, true, Avail::DeviceAndEnv},
    {Entity::EnvDewPoint, "sensor", "env_dew_point", "Dew point",
     "env/state", "dew_point", "temperature", E4M_DEG, true, false, true,
     Avail::DeviceAndEnv},
    {Entity::EnvAbsHumidity, "sensor", "env_abs_humidity",
     "Absolute humidity", "env/state", "abs_humidity", nullptr, E4M_CUBIC,
     true, false, true, Avail::DeviceAndEnv},
    {Entity::EnvGas, "sensor", "env_gas", "Gas resistance", "env/state",
     "gas_kohm", nullptr, E4M_KOHM, true, false, true, Avail::DeviceAndEnv},
    {Entity::EnvIaq, "sensor", "env_iaq", "IAQ", "env/state", "iaq", "aqi",
     nullptr, true, false, true, Avail::DeviceAndEnv},
    {Entity::EnvStaticIaq, "sensor", "env_static_iaq", "Static IAQ",
     "env/state", "static_iaq", "aqi", nullptr, true, false, true,
     Avail::DeviceAndEnv},
    {Entity::EnvGasPct, "sensor", "env_gas_pct", "Gas percentage",
     "env/state", "gas_pct", nullptr, "%", true, false, true,
     Avail::DeviceAndEnv},
    {Entity::EnvCo2eq, "sensor", "env_co2eq", "CO2 equivalent", "env/state",
     "co2eq", nullptr, "ppm", true, false, true, Avail::DeviceAndEnv},
    {Entity::EnvBvoc, "sensor", "env_bvoc", "Breath VOC equivalent",
     "env/state", "bvoc", nullptr, "ppm", true, false, true,
     Avail::DeviceAndEnv},
    {Entity::EnvVentilate, "binary_sensor", "env_ventilate", "Ventilate",
     "env/state", "ventilate", nullptr, nullptr, false, false, true,
     Avail::DeviceAndEnv},
    {Entity::EnvHumidify, "binary_sensor", "env_humidify", "Humidify",
     "env/state", "humidify", nullptr, nullptr, false, false, true,
     Avail::DeviceAndEnv},
    {Entity::WifiRssi, "sensor", "wifi_rssi", "Wi-Fi signal", "sys/state",
     "rssi", "signal_strength", "dBm", true, true, true, Avail::Device},
    {Entity::Uptime, "sensor", "uptime", "Uptime", "sys/state", "uptime_s",
     "duration", "s", false, true, false, Avail::Device},
    {Entity::Ip, "sensor", "ip", "IP address", "sys/state", "ip", nullptr,
     nullptr, false, true, false, Avail::Device},
    {Entity::Firmware, "sensor", "firmware", "Firmware", "sys/state", "fw",
     nullptr, nullptr, false, true, false, Avail::Device},
};

const SensorSpec* find_spec(Entity e) {
  for (const SensorSpec& s : kSpecs) {
    if (s.id == e) return &s;
  }
  return nullptr;
}

// The unit link is a field of hvac/state: online while it is true.
constexpr const char* kUnitLink =
    "{{ 'online' if value_json.link|default(false) else 'offline' }}";

void write_availability_for(Writer& w, Avail a) {
  switch (a) {
    case Avail::DeviceAndEnv:
      write_availability(w, {{"availability"}, {"env/availability"}});
      break;
    case Avail::DeviceAndUnit:
      write_availability(w, {{"availability"}, {"hvac/state", kUnitLink}});
      break;
    case Avail::Device:
      write_availability(w, {{"availability"}});
      break;
  }
}

// `{{ value_json.<field>|default('None') }}`: a missing field reads as
// unknown instead of an empty string.
size_t field_template(char* out, size_t cap, std::string_view field) {
  constexpr std::string_view head = "{{ value_json.";
  constexpr std::string_view tail = "|default('None') }}";
  if (head.size() + field.size() + tail.size() + 1 > cap) return 0;
  size_t n = 0;
  for (char c : head) out[n++] = c;
  for (char c : field) out[n++] = c;
  for (char c : tail) out[n++] = c;
  return n;
}

// A demand flag is left out while unknown: that must not read as OFF.
size_t flag_template(char* out, size_t cap, std::string_view field) {
  const std::string_view parts[] = {
      "{{ 'None' if value_json.", field, " is not defined else 'ON' if ",
      "value_json.", field, " else 'OFF' }}"};
  size_t n = 0;
  for (const std::string_view part : parts) {
    if (n + part.size() > cap) return 0;
    for (char c : part) out[n++] = c;
  }
  return n;
}

bool build_sensor(const SensorSpec& s, const DiscoveryContext& ctx,
                  Writer& w) {
  w.begin_object();
  write_entity_header(w, ctx, s.object_id, s.name);
  write_availability_for(w, s.avail);
  write_rel_topic(w, "state_topic", s.state_suffix);
  const bool binary = std::string_view(s.component) == "binary_sensor";
  if (s.id == Entity::Operating) {
    w.key("value_template")
        .value("{{ 'ON' if value_json.operating|default(false) else 'OFF' }}");
  } else if (binary) {
    char tpl[128];
    const size_t n = flag_template(tpl, sizeof tpl, s.field);
    w.key("value_template").value(std::string_view(tpl, n));
  } else {
    char tpl[96];
    const size_t n = field_template(tpl, sizeof tpl, s.field);
    w.key("value_template").value(std::string_view(tpl, n));
  }
  if (s.device_class) w.key("device_class").value(s.device_class);
  if (s.unit) w.key("unit_of_measurement").value(s.unit);
  if (s.measurement) w.key("state_class").value("measurement");
  if (s.diagnostic) w.key("entity_category").value("diagnostic");
  if (!s.enabled_by_default) w.key("enabled_by_default").value(false);
  w.end_object();
  return w.complete();
}

bool build_button(const DiscoveryContext& ctx, Writer& w) {
  w.begin_object();
  write_entity_header(w, ctx, "reboot", "Reboot");
  write_availability_for(w, Avail::Device);
  write_rel_topic(w, "command_topic", "sys/set");
  w.key("payload_press").value("{\"reboot\":true}");
  w.key("device_class").value("restart");
  w.key("entity_category").value("config");
  w.key("qos").value(1);
  w.end_object();
  return w.complete();
}

// Templates avoid double quotes so JSON escaping stays short. A missing
// field reads as `None` (unknown) instead of an empty string.
constexpr const char* kModeState =
    "{{ 'off' if value_json.power=='off' else 'fan_only' if "
    "value_json.mode=='fan' else value_json.mode|default('None') }}";
constexpr const char* kModeCommand =
    "{% if value=='off' %}{\"power\":\"off\"}{% else %}{\"power\":\"on\","
    "\"mode\":\"{{ 'fan' if value=='fan_only' else value }}\"}{% endif %}";
constexpr const char* kAction =
    "{{ 'off' if value_json.power=='off' else 'idle' if not "
    "value_json.operating else {'heat':'heating','dry':'drying','fan':'fan'}"
    ".get(value_json.mode,'cooling') }}";

template <typename E>
void write_token_list(Writer& w, std::string_view key, E last) {
  w.key(key).begin_array();
  for (int i = 0; i <= static_cast<int>(last); ++i) {
    w.value(to_token(static_cast<E>(i)));
  }
  w.end_array();
}

void write_state_template(Writer& w, std::string_view key,
                          std::string_view field) {
  char tpl[96];
  const size_t n = field_template(tpl, sizeof tpl, field);
  w.key(key).value(std::string_view(tpl, n));
}

// One climate attribute with HA's official discovery abbreviations (the
// long names would not fit the size limit): <p>_stat_t, _stat_tpl, _cmd_t,
// _cmd_tpl.
void write_attr(Writer& w, std::string_view p, std::string_view field,
                std::string_view cmd_tpl) {
  char key[40];
  auto make = [&key, &p](std::string_view tail) {
    size_t n = 0;
    for (char c : p) key[n++] = c;
    for (char c : tail) key[n++] = c;
    return std::string_view(key, n);
  };
  write_rel_topic(w, make("_stat_t"), "hvac/state");
  write_state_template(w, make("_stat_tpl"), field);
  write_rel_topic(w, make("_cmd_t"), "hvac/set");
  w.key(make("_cmd_tpl")).value(cmd_tpl);
}

bool build_climate(const EntityFeatures& f, const DiscoveryContext& ctx,
                   Writer& w) {
  w.begin_object();
  write_entity_header(w, ctx, "climate", "");
  write_availability_for(w, Avail::DeviceAndUnit);
  w.key("qos").value(1);

  w.key("modes").begin_array();
  for (const char* m : {"off", "auto", "cool", "dry", "fan_only"}) w.value(m);
  if (f.heat_supported) w.value("heat");
  w.end_array();
  write_rel_topic(w, "mode_stat_t", "hvac/state");
  w.key("mode_stat_tpl").value(kModeState);
  write_rel_topic(w, "mode_cmd_t", "hvac/set");
  w.key("mode_cmd_tpl").value(kModeCommand);

  write_attr(w, "temp", "setpoint", "{\"setpoint\":{{ value }}}");
  write_rel_topic(w, "curr_temp_t", "hvac/state");
  write_state_template(w, "curr_temp_tpl", "room_temp");
  w.key("temp_unit").value("C");
  w.key("min_temp").value(static_cast<uint64_t>(f.min_c));
  w.key("max_temp").value(static_cast<uint64_t>(f.max_c));
  w.key("temp_step").value(f.step == 0.5f ? 0.5f : 1.0f, 1);
  w.key("precision").value(0.5f, 1);

  write_token_list<Fan>(w, "fan_modes", Fan::L4);
  write_attr(w, "fan_mode", "fan", "{\"fan\":\"{{ value }}\"}");
  write_token_list<Vane>(w, "swing_modes", Vane::Swing);
  write_attr(w, "swing_mode", "vane", "{\"vane\":\"{{ value }}\"}");
  write_token_list<WideVane>(w, "swing_h_modes", WideVane::Swing);
  write_attr(w, "swing_h_mode", "wide_vane",
             "{\"wide_vane\":\"{{ value }}\"}");

  write_rel_topic(w, "act_t", "hvac/state");
  w.key("act_tpl").value(kAction);
  w.end_object();
  return w.complete();
}

}  // namespace

bool ProductCatalog::enabled(size_t i) const {
  if (!f_.discovery || i >= kEntityCount) return false;
  const bool env = f_.sensor_kind != SensorKind::None;
  const bool bme = f_.sensor_kind == SensorKind::Bme688;
  switch (static_cast<Entity>(i)) {
    case Entity::Climate:
    case Entity::RoomTemp:
    case Entity::Compressor:
    case Entity::Operating:
    case Entity::WifiRssi:
    case Entity::Uptime:
    case Entity::Ip:
    case Entity::Firmware:
    case Entity::Reboot:
      return true;
    case Entity::EnvTemperature:
    case Entity::EnvHumidity:
    case Entity::EnvPressure:
    case Entity::EnvDewPoint:
    case Entity::EnvAbsHumidity:
    case Entity::EnvVentilate:
    case Entity::EnvHumidify:
      return env;
    case Entity::EnvPressureSl:
      return env && f_.altitude_set;
    case Entity::EnvGas:
      return bme;
    case Entity::EnvIaq:
    case Entity::EnvStaticIaq:
    case Entity::EnvGasPct:
    case Entity::EnvCo2eq:
    case Entity::EnvBvoc:
      return f_.has_iaq();
    case Entity::Count:
      break;
  }
  return false;
}

std::string_view ProductCatalog::component(size_t i) const {
  switch (static_cast<Entity>(i)) {
    case Entity::Climate: return "climate";
    case Entity::Reboot: return "button";
    default: break;
  }
  const SensorSpec* s = find_spec(static_cast<Entity>(i));
  return s ? std::string_view(s->component) : std::string_view();
}

std::string_view ProductCatalog::object_id(size_t i) const {
  switch (static_cast<Entity>(i)) {
    case Entity::Climate: return "climate";
    case Entity::Reboot: return "reboot";
    default: break;
  }
  const SensorSpec* s = find_spec(static_cast<Entity>(i));
  return s ? std::string_view(s->object_id) : std::string_view();
}

bool ProductCatalog::build(size_t i, const DiscoveryContext& ctx,
                           Writer& w) const {
  switch (static_cast<Entity>(i)) {
    case Entity::Climate: return build_climate(f_, ctx, w);
    case Entity::Reboot: return build_button(ctx, w);
    default: break;
  }
  const SensorSpec* s = find_spec(static_cast<Entity>(i));
  return s != nullptr && build_sensor(*s, ctx, w);
}

}  // namespace e4m::mqtt_bridge
