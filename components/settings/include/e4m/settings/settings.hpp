#pragma once

#include "e4m/settings/group_auth.hpp"
#include "e4m/settings/group_env.hpp"
#include "e4m/settings/group_mqtt.hpp"
#include "e4m/settings/group_net.hpp"
#include "e4m/settings/group_unit.hpp"
#include "e4m/settings/settings_set.hpp"

namespace e4m::settings {

// This firmware's groups: platform net/mqtt/auth plus product unit/env. A
// future firmware lists its own codecs in its own SettingsSet.
class Settings : public SettingsSet<NetCodec, MqttCodec, AuthCodec, UnitCodec,
                                    EnvCodec> {
 public:
  using Base = SettingsSet<NetCodec, MqttCodec, AuthCodec, UnitCodec, EnvCodec>;
  using Base::Base;

  // Full values, secrets included: for the owning component only. Use
  // view<C>() for anything that leaves the device.
  const NetSettings& net() const { return get<NetCodec>(); }
  const MqttSettings& mqtt() const { return get<MqttCodec>(); }
  const AuthRecord& auth() const { return get<AuthCodec>(); }
  const UnitSettings& unit() const { return get<UnitCodec>(); }
  const EnvSettings& env() const { return get<EnvCodec>(); }
};

}  // namespace e4m::settings
