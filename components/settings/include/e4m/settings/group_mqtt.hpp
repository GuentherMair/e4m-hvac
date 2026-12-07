#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/settings/device_context.hpp"
#include "e4m/settings/fixed_string.hpp"
#include "e4m/settings/result.hpp"
#include "e4m/settings/rules.hpp"
#include "e4m/types.hpp"

// PLATFORM group: broker connection and topic layout.
namespace e4m::settings {

struct MqttSettings {
  FixedString<kHostMax> host;  // empty disables MQTT
  uint16_t port = 1883;
  FixedString<kCredentialMax> user;
  FixedString<kCredentialMax> password;  // secret
  FixedString<kBaseTopicMax> base_topic;  // may contain one `{host}`
  bool discovery = true;
  FixedString<kPrefixMax> discovery_prefix;
  uint16_t env_interval_s = 30;

  friend bool operator==(const MqttSettings& a, const MqttSettings& b) {
    return a.host == b.host && a.port == b.port && a.user == b.user &&
           a.password == b.password && a.base_topic == b.base_topic &&
           a.discovery == b.discovery &&
           a.discovery_prefix == b.discovery_prefix &&
           a.env_interval_s == b.env_interval_s;
  }
};

// Absent = keep; `password` present = set, `clear_password` deletes it.
struct MqttPatch {
  std::optional<std::string_view> host;
  std::optional<int32_t> port;
  std::optional<std::string_view> user;
  std::optional<std::string_view> password;
  bool clear_password = false;
  std::optional<std::string_view> base_topic;
  std::optional<bool> discovery;
  std::optional<std::string_view> discovery_prefix;
  std::optional<int32_t> env_interval_s;
};

struct MqttPublic {
  FixedString<kHostMax> host;
  uint16_t port = 1883;
  FixedString<kCredentialMax> user;
  bool password_set = false;
  FixedString<kBaseTopicMax> base_topic;
  bool discovery = true;
  FixedString<kPrefixMax> discovery_prefix;
  uint16_t env_interval_s = 30;
};

MqttPublic public_view(const MqttSettings& v);

struct MqttCodec {
  using Value = MqttSettings;
  using Patch = MqttPatch;
  using Public = MqttPublic;
  static constexpr ConfigGroup kGroup = ConfigGroup::Mqtt;
  static constexpr const char* kKey = "mqtt";
  static constexpr uint8_t kVersion = 1;
  static constexpr size_t kMaxPayload = 300;

  static Value defaults(const DeviceContext& ctx);
  static void validate(const Value& current, const Patch& patch, Errors& errs);
  static Value apply(const Value& current, const Patch& patch);
  static size_t serialize(const Value& v, uint8_t* out, size_t cap);
  static bool deserialize(uint8_t version, const uint8_t* p, size_t n,
                          Value& out);
  static Public public_view(const Value& v) { return settings::public_view(v); }
};

}  // namespace e4m::settings
