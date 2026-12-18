#pragma once

#include "e4m/settings/group_env.hpp"
#include "e4m/settings/group_unit.hpp"
#include "e4m/settings/settings.hpp"

namespace e4m::settings {

// The platform's net, mqtt and auth plus the heat pump and the sensors.
class Settings : public PlatformSettings<UnitCodec, EnvCodec> {
 public:
  using PlatformSettings<UnitCodec, EnvCodec>::PlatformSettings;
  const UnitSettings& unit() const { return get<UnitCodec>(); }
  const EnvSettings& env() const { return get<EnvCodec>(); }
};

}  // namespace e4m::settings
