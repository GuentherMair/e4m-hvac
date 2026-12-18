#pragma once

#include <string_view>

#include "e4m/mqtt_bridge/config.hpp"
#include "e4m/mqtt_link/connection.hpp"
#include "e4m/settings/settings.hpp"

namespace e4m::mqtt_bridge {

// What the build contributes to the configuration (E4M_SENSOR, E4M_BSEC2).
struct BuildFlags {
  SensorKind sensor_kind = SensorKind::None;
  bool bsec2 = false;
};

// Assembles the Bridge configuration from the settings. The views inside the
// returned MqttConfig point into this object: keep it alive and unchanged.
class ConfigBuilder {
 public:
  const MqttConfig& build(const settings::Settings& s,
                          const DeviceFacts& facts, const BuildFlags& flags) {
    const settings::MqttSettings& m = s.mqtt();
    const settings::UnitSettings& u = s.unit();
    const settings::EnvSettings& e = s.env();

    cfg_ = MqttConfig{};
    static_cast<EngineConfig&>(cfg_) =
        engine_.build(m, s.net().hostname.view(), facts);
    cfg_.env_interval_s = e.interval_s;
    cfg_.heat_supported = u.heat_supported;
    cfg_.min_c = u.min_c;
    cfg_.max_c = u.max_c;
    cfg_.step = u.step == settings::Step::Half ? 0.5f : 1.0f;
    cfg_.sensor_kind = flags.sensor_kind;
    cfg_.bsec2 = flags.bsec2;
    if (e.altitude_m != 0) cfg_.altitude_m = static_cast<float>(e.altitude_m);
    if (e.out_src == OutdoorSource::Mqtt) {
      out_topic_.assign(e.out_topic.view());
      out_path_.assign(e.out_path.view());
      cfg_.out_topic = out_topic_.view();
      cfg_.out_path = out_path_.view();
      cfg_.out_fahrenheit = u.display_f;
    }
    return cfg_;
  }

 private:
  EngineConfigBuilder engine_;
  net::Text<settings::kOutTopicMax> out_topic_;
  net::Text<settings::kJsonPathMax> out_path_;
  MqttConfig cfg_;
};

}  // namespace e4m::mqtt_bridge
