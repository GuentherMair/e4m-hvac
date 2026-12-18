#include <unity.h>

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "e4m/mqtt_bridge/glue_config.hpp"
#include "e4m/mqtt_bridge/start.hpp"
#include "e4m/net/naming.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/product_events.hpp"
#include "e4m/settings/blob.hpp"
#include "settings_fake_store.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;

void setUp() {}
void tearDown() {}

namespace {

void check_sv(std::string_view expected, std::string_view actual) {
  TEST_ASSERT_EQUAL_UINT32(expected.size(), actual.size());
  if (!expected.empty()) {
    TEST_ASSERT_EQUAL_STRING_LEN(expected.data(), actual.data(),
                                 expected.size());
  }
}

void test_start_header_is_pure() {
  mqtt_link::Deps d;
  TEST_ASSERT_NULL(d.settings);
  TEST_ASSERT_NULL(d.guard.lock);
  TEST_ASSERT_NULL(d.debug.apply);
}

// ---- configuration from settings ------------------------------------------

using Store = fakes::FakeStore;

struct Rig {
  Store store;
  settings::Settings s;
  explicit Rig(const net::Mac& mac)
      : s(store, nullptr, settings::DeviceContext{mac}) {
    s.load_all();
  }
};

const net::Mac kMac = {0x10, 0x20, 0x30, 0xAB, 0xCD, 0x0E};
const DeviceFacts kFacts{kMac, "9"};

void test_config_defaults() {
  Rig r(kMac);
  ConfigBuilder b;
  BuildFlags f;
  f.sensor_kind = SensorKind::Bme688;
  f.bsec2 = true;
  const MqttConfig& c = b.build(r.s, DeviceFacts{kMac, "1.2.3"}, f);
  check_sv("hvac-abcd0e", c.hostname);
  check_sv("abcd0e", c.node_id);
  check_sv("e4m/{host}", c.base_topic_template);
  check_sv("homeassistant", c.discovery_prefix);
  check_sv("1.2.3", c.fw_version);
  TEST_ASSERT_TRUE(c.discovery);
  TEST_ASSERT_EQUAL_UINT16(30, c.env_interval_s);
  TEST_ASSERT_TRUE(c.heat_supported);
  TEST_ASSERT_EQUAL_UINT8(16, c.min_c);
  TEST_ASSERT_EQUAL_UINT8(31, c.max_c);
  TEST_ASSERT_EQUAL_FLOAT(1.0f, c.step);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(SensorKind::Bme688),
                        static_cast<int>(c.sensor_kind));
  TEST_ASSERT_TRUE(c.bsec2);
  TEST_ASSERT_FALSE(c.altitude_m.has_value());
  TEST_ASSERT_TRUE(c.out_topic.empty());
  TEST_ASSERT_FALSE(c.out_fahrenheit);
}

void test_outdoor_input_is_configured_only_for_the_mqtt_source() {
  Rig r(kMac);
  settings::EnvPatch ep;
  ep.out_src = static_cast<int32_t>(OutdoorSource::Mqtt);
  ep.out_topic = "zigbee2mqtt/Garten";
  ep.out_path = ".main.temp";
  ep.out_url = "https://example.org/t";
  TEST_ASSERT_TRUE(r.s.update(ep).ok());
  settings::UnitPatch up;
  up.display_f = true;
  TEST_ASSERT_TRUE(r.s.update(up).ok());
  ConfigBuilder b;
  const MqttConfig& c = b.build(r.s, kFacts, BuildFlags{});
  check_sv("zigbee2mqtt/Garten", c.out_topic);
  check_sv(".main.temp", c.out_path);
  TEST_ASSERT_TRUE(c.out_fahrenheit);

  settings::EnvPatch rest;
  rest.out_src = static_cast<int32_t>(OutdoorSource::Rest);
  TEST_ASSERT_TRUE(r.s.update(rest).ok());
  TEST_ASSERT_TRUE(b.build(r.s, kFacts, BuildFlags{}).out_topic.empty());

  settings::EnvPatch off;
  off.out_src = static_cast<int32_t>(OutdoorSource::None);
  TEST_ASSERT_TRUE(r.s.update(off).ok());
  TEST_ASSERT_TRUE(b.build(r.s, kFacts, BuildFlags{}).out_topic.empty());
}

void test_config_follows_settings() {
  Rig r(kMac);
  settings::UnitPatch up;
  up.min_c = 18;
  up.max_c = 28;
  up.step = 0.5f;
  up.heat_supported = false;
  TEST_ASSERT_TRUE(r.s.update(up).ok());
  settings::EnvPatch ep;
  ep.altitude_m = 350;
  ep.interval_s = 60;
  TEST_ASSERT_TRUE(r.s.update(ep).ok());
  settings::NetPatch np;
  np.hostname = "attic";
  TEST_ASSERT_TRUE(r.s.update(np).ok());
  settings::MqttPatch mp;
  mp.base_topic = "home/{host}/ac";
  mp.discovery = false;
  TEST_ASSERT_TRUE(r.s.update(mp).ok());

  ConfigBuilder b;
  const MqttConfig& c = b.build(r.s, kFacts, BuildFlags{});
  check_sv("attic", c.hostname);
  check_sv("home/{host}/ac", c.base_topic_template);
  TEST_ASSERT_FALSE(c.discovery);
  TEST_ASSERT_EQUAL_UINT16(60, c.env_interval_s);
  TEST_ASSERT_FALSE(c.heat_supported);
  TEST_ASSERT_EQUAL_UINT8(18, c.min_c);
  TEST_ASSERT_EQUAL_UINT8(28, c.max_c);
  TEST_ASSERT_EQUAL_FLOAT(0.5f, c.step);
  TEST_ASSERT_TRUE(c.altitude_m.has_value());
  TEST_ASSERT_EQUAL_FLOAT(350.0f, *c.altitude_m);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(SensorKind::None),
                        static_cast<int>(c.sensor_kind));
}

void test_config_negative_altitude_is_set() {
  Rig r(kMac);
  settings::EnvPatch ep;
  ep.altitude_m = -100;
  TEST_ASSERT_TRUE(r.s.update(ep).ok());
  ConfigBuilder b;
  const MqttConfig& c = b.build(r.s, kFacts, BuildFlags{});
  TEST_ASSERT_TRUE(c.altitude_m.has_value());
  TEST_ASSERT_EQUAL_FLOAT(-100.0f, *c.altitude_m);
}

// Up to 1.1 the interval ended the mqtt record: the rest still loads, it is
// not taken over.
void test_an_old_mqtt_record_loads_without_its_interval() {
  Store store;
  std::vector<uint8_t> old = {1, 0, 0x5B, 0x07, 0, 0, 1, 'b', 1, 1, 'h',
                              120, 0, 0, 0, 0, 0};
  store.put_raw("mqtt", [&] {
    settings::seal_blob(old.data(), 13, old.size());
    return old;
  }());
  settings::Settings s{store, nullptr, settings::DeviceContext{kMac}};
  s.load_all();
  ConfigBuilder b;
  const MqttConfig& c = b.build(s, kFacts, BuildFlags{});
  check_sv("b", c.base_topic_template);
  check_sv("h", c.discovery_prefix);
  TEST_ASSERT_EQUAL_UINT16(30, c.env_interval_s);
}

}  // namespace

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_start_header_is_pure);
  RUN_TEST(test_config_defaults);
  RUN_TEST(test_outdoor_input_is_configured_only_for_the_mqtt_source);
  RUN_TEST(test_config_follows_settings);
  RUN_TEST(test_config_negative_altitude_is_set);
  RUN_TEST(test_an_old_mqtt_record_loads_without_its_interval);
  return UNITY_END();
}
