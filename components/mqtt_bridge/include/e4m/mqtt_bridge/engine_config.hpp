#pragma once

#include <string_view>

namespace e4m::mqtt_bridge {

// Views must stay valid only for the configure() call; the bridge copies.
struct EngineConfig {
  std::string_view base_topic_template = "e4m/{host}";
  std::string_view hostname;
  bool discovery = true;
  std::string_view discovery_prefix = "homeassistant";
  std::string_view node_id;     // last 6 hex digits of the MAC
  std::string_view fw_version;  // <= 32 bytes, longer is cut
};

}  // namespace e4m::mqtt_bridge
