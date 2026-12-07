#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/mqtt_bridge/engine_discovery.hpp"
#include "e4m/types.hpp"

// Product part: the Home Assistant entity list of docs/spec/mqtt.md.
namespace e4m::mqtt_bridge {

enum class Entity : uint8_t {
  Climate,
  RoomTemp,
  Compressor,
  Operating,
  EnvTemperature,
  EnvHumidity,
  EnvPressure,
  EnvPressureSl,
  EnvDewPoint,
  EnvAbsHumidity,
  EnvGas,
  EnvIaq,
  EnvStaticIaq,
  EnvGasPct,
  EnvCo2eq,
  EnvBvoc,
  EnvVentilate,
  EnvHumidify,
  WifiRssi,
  Uptime,
  Ip,
  Firmware,
  Reboot,
  Count
};
constexpr size_t kEntityCount = static_cast<size_t>(Entity::Count);
static_assert(kEntityCount <= kMaxEntities);

constexpr std::string_view kManufacturer = "e4m-hvac";
constexpr std::string_view kModel = "Atom S3 Lite";

struct EntityFeatures {
  bool discovery = false;
  bool heat_supported = true;
  uint8_t min_c = 16;
  uint8_t max_c = 31;
  float step = 1.0f;
  SensorKind sensor_kind = SensorKind::None;
  bool bsec2 = false;
  bool altitude_set = false;

  // IAQ exists only on a BME688 under BSEC2 (never on the ENV IV).
  bool has_iaq() const { return sensor_kind == SensorKind::Bme688 && bsec2; }
};

class ProductCatalog final : public IEntityCatalog {
 public:
  explicit ProductCatalog(const EntityFeatures& f) : f_(f) {}

  size_t count() const override { return kEntityCount; }
  bool enabled(size_t i) const override;
  std::string_view component(size_t i) const override;
  std::string_view object_id(size_t i) const override;
  bool build(size_t i, const DiscoveryContext& ctx,
             json::Writer& w) const override;

 private:
  const EntityFeatures& f_;
};

}  // namespace e4m::mqtt_bridge
