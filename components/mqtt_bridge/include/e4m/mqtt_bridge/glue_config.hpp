#pragma once

#include <cstdint>
#include <string_view>

#include "e4m/mqtt_bridge/config.hpp"
#include "e4m/net/naming.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/types.hpp"

namespace e4m::mqtt_bridge {

// What the build contributes to the configuration.
struct BuildFlags {
  SensorKind sensor_kind = SensorKind::None;
  bool bsec2 = false;
  std::string_view fw_version;
};

// Broker connection parameters, secrets included. The client is restarted
// when this value changes. Never log it.
struct Connection {
  net::Text<settings::kHostMax> host;
  uint16_t port = 1883;
  net::Text<settings::kCredentialMax> user;
  net::Text<settings::kCredentialMax> password;
  net::Text<settings::kHostnameMax> client_id;  // the effective hostname

  bool wanted() const { return !host.view().empty(); }
  bool operator==(const Connection& o) const {
    return host.view() == o.host.view() && port == o.port &&
           user.view() == o.user.view() &&
           password.view() == o.password.view() &&
           client_id.view() == o.client_id.view();
  }
  bool operator!=(const Connection& o) const { return !(*this == o); }
  void wipe() {
    static const char kZeros[settings::kCredentialMax] = {};
    password.assign(std::string_view(kZeros, sizeof kZeros));
    password.assign({});
    user.assign(std::string_view(kZeros, sizeof kZeros));
    user.assign({});
  }
};

// Header only on purpose: the host build of mqtt_bridge must not need the
// settings and net libraries unless a test includes this file.
//
// Assembles the Bridge configuration from the settings. The views inside the
// returned MqttConfig point into this object: keep it alive and unchanged.
class ConfigBuilder {
 public:
  const MqttConfig& build(const settings::Settings& s, const net::Mac& mac,
                          const BuildFlags& flags) {
    const settings::MqttSettings& m = s.mqtt();
    const settings::UnitSettings& u = s.unit();
    const settings::EnvSettings& e = s.env();

    base_.assign(m.base_topic.view());
    prefix_.assign(m.discovery_prefix.view());
    host_ = net::effective_hostname(s.net().hostname.view(), mac);
    node_ = node_id(mac);
    fw_.assign(flags.fw_version.substr(0, 32));

    cfg_ = MqttConfig{};
    cfg_.base_topic_template = base_.view();
    cfg_.hostname = host_.view();
    cfg_.discovery = m.discovery;
    cfg_.discovery_prefix = prefix_.view();
    cfg_.node_id = node_.view();
    cfg_.fw_version = fw_.view();

    cfg_.env_interval_s = m.env_interval_s;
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

  static Connection connection(const settings::Settings& s,
                               const net::Mac& mac) {
    const settings::MqttSettings& m = s.mqtt();
    Connection c;
    c.host.assign(m.host.view());
    c.port = m.port;
    c.user.assign(m.user.view());
    c.password.assign(m.password.view());
    c.client_id = net::effective_hostname(s.net().hostname.view(), mac);
    return c;
  }

 private:
  // Last 3 MAC bytes as lowercase hex.
  static net::Text<6> node_id(const net::Mac& mac) {
    static const char kHex[] = "0123456789abcdef";
    char out[6];
    for (size_t i = 0; i < 3; ++i) {
      out[2 * i] = kHex[mac[3 + i] >> 4];
      out[2 * i + 1] = kHex[mac[3 + i] & 0x0F];
    }
    net::Text<6> t;
    t.assign(std::string_view(out, 6));
    return t;
  }

  net::Text<settings::kBaseTopicMax> base_;
  net::Text<settings::kHostnameMax> host_;
  net::Text<settings::kPrefixMax> prefix_;
  net::Text<6> node_;
  net::Text<32> fw_;
  net::Text<settings::kOutTopicMax> out_topic_;
  net::Text<settings::kJsonPathMax> out_path_;
  MqttConfig cfg_;
};

}  // namespace e4m::mqtt_bridge
