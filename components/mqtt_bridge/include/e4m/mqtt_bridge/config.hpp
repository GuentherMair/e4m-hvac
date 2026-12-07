#pragma once

#include <cstdint>
#include <optional>

#include "e4m/mqtt_bridge/engine_config.hpp"
#include "e4m/types.hpp"

namespace e4m::mqtt_bridge {

// Product part. The glue fills it from the mqtt, unit and env settings.
// It carries no credentials by design.
struct ProductConfig {
  uint16_t env_interval_s = 30;  // clamped to 10..300
  bool heat_supported = true;
  uint8_t min_c = 16;
  uint8_t max_c = 31;
  float step = 1.0f;  // 1.0 or 0.5, anything else counts as 1.0
  SensorKind sensor_kind = SensorKind::None;
  bool bsec2 = false;                // IAQ fields exist (E4M_BSEC2 build)
  std::optional<float> altitude_m;   // nullopt = not set, no pressure_sl
};

struct MqttConfig : EngineConfig, ProductConfig {};

constexpr uint16_t kEnvIntervalMinS = 10;
constexpr uint16_t kEnvIntervalMaxS = 300;

}  // namespace e4m::mqtt_bridge
