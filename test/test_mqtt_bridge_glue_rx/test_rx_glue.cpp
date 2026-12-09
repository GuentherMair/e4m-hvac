#include <unity.h>

#include <array>
#include <string>
#include <string_view>

#include "e4m/mqtt_bridge/glue_config.hpp"
#include "e4m/mqtt_bridge/rx_assembler.hpp"
#include "e4m/mqtt_bridge/start.hpp"
#include "e4m/net/naming.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/types.hpp"
#include "settings_fake_store.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using Result = RxAssembler::Result;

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

void test_single_fragment_message() {
  RxAssembler a;
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(Result::Complete),
      static_cast<int>(a.feed("e4m/x/hvac/set", "{\"power\":\"on\"}", 0, 14,
                              false)));
  check_sv("e4m/x/hvac/set", a.topic());
  check_sv("{\"power\":\"on\"}", a.payload());
  TEST_ASSERT_FALSE(a.retained());
  TEST_ASSERT_FALSE(a.active());
}

void test_empty_payload_completes_immediately() {
  RxAssembler a;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Complete),
                        static_cast<int>(a.feed("t", "", 0, 0, true)));
  TEST_ASSERT_EQUAL_UINT32(0, a.payload().size());
  TEST_ASSERT_TRUE(a.retained());
}

void test_fragments_are_joined() {
  RxAssembler a;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Pending),
                        static_cast<int>(a.feed("topic", "abc", 0, 9, false)));
  TEST_ASSERT_TRUE(a.active());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Pending),
                        static_cast<int>(a.feed("", "def", 3, 9, false)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Complete),
                        static_cast<int>(a.feed("", "ghi", 6, 9, false)));
  check_sv("topic", a.topic());
  check_sv("abcdefghi", a.payload());
}

void test_payload_with_nul_bytes_is_kept() {
  RxAssembler a;
  const std::string p("a\0b", 3);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Complete),
                        static_cast<int>(a.feed("t", p, 0, 3, false)));
  check_sv(p, a.payload());
}

void test_oversize_keeps_marker_length() {
  RxAssembler a;
  const size_t total = 5000;
  const std::string chunk(1000, 'x');
  Result r = Result::Pending;
  for (size_t off = 0; off < total; off += chunk.size()) {
    r = a.feed(off == 0 ? "t" : "", chunk, off, total, false);
  }
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Complete),
                        static_cast<int>(r));
  // 513 bytes: one over the command limit, so Bridge counts and drops it.
  TEST_ASSERT_EQUAL_UINT32(kMaxCommandBytes + 1, a.payload().size());
}

void test_exact_limit_is_not_marked_oversize() {
  RxAssembler a;
  const std::string p(kMaxCommandBytes, 'y');
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(Result::Complete),
      static_cast<int>(a.feed("t", p, 0, p.size(), false)));
  TEST_ASSERT_EQUAL_UINT32(kMaxCommandBytes, a.payload().size());
  RxAssembler b;
  const std::string q(kMaxCommandBytes + 1, 'y');
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(Result::Complete),
      static_cast<int>(b.feed("t", q, 0, q.size(), false)));
  TEST_ASSERT_EQUAL_UINT32(kMaxCommandBytes + 1, b.payload().size());
}

void test_continuation_without_start_is_dropped() {
  RxAssembler a;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Dropped),
                        static_cast<int>(a.feed("", "abc", 3, 9, false)));
  TEST_ASSERT_FALSE(a.active());
}

void test_gap_is_dropped() {
  RxAssembler a;
  a.feed("t", "abc", 0, 9, false);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Dropped),
                        static_cast<int>(a.feed("", "ghi", 6, 9, false)));
  TEST_ASSERT_FALSE(a.active());
  // Next message starts clean.
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Complete),
                        static_cast<int>(a.feed("u", "z", 0, 1, false)));
  check_sv("u", a.topic());
  check_sv("z", a.payload());
}

void test_new_first_fragment_discards_incomplete_message() {
  RxAssembler a;
  a.feed("old", "abc", 0, 9, true);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Complete),
                        static_cast<int>(a.feed("new", "q", 0, 1, false)));
  check_sv("new", a.topic());
  check_sv("q", a.payload());
  TEST_ASSERT_FALSE(a.retained());
}

void test_data_beyond_total_is_dropped() {
  RxAssembler a;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Dropped),
                        static_cast<int>(a.feed("t", "abcd", 0, 3, false)));
  a.feed("t", "ab", 0, 4, false);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Dropped),
                        static_cast<int>(a.feed("", "cde", 2, 4, false)));
}

void test_topic_boundary() {
  RxAssembler a;
  const std::string ok(kMaxTopic, 't');
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Complete),
                        static_cast<int>(a.feed(ok, "x", 0, 1, false)));
  check_sv(ok, a.topic());
  const std::string too_long(kMaxTopic + 1, 't');
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Dropped),
                        static_cast<int>(a.feed(too_long, "x", 0, 1, false)));
}

void test_too_long_topic_is_dropped_only_at_the_end() {
  RxAssembler a;
  const std::string too_long(kMaxTopic + 1, 't');
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Pending),
                        static_cast<int>(a.feed(too_long, "ab", 0, 4, false)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Result::Dropped),
                        static_cast<int>(a.feed("", "cd", 2, 4, false)));
}

// The glue start header is public: no IDF type may leak into it.
void test_start_header_is_pure() {
  Deps d;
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

void test_config_defaults() {
  Rig r(kMac);
  ConfigBuilder b;
  BuildFlags f;
  f.sensor_kind = SensorKind::Bme688;
  f.bsec2 = true;
  f.fw_version = "1.2.3";
  const MqttConfig& c = b.build(r.s, kMac, f);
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
  const MqttConfig& c = b.build(r.s, kMac, BuildFlags{});
  check_sv("zigbee2mqtt/Garten", c.out_topic);
  check_sv(".main.temp", c.out_path);
  TEST_ASSERT_TRUE(c.out_fahrenheit);

  settings::EnvPatch rest;
  rest.out_src = static_cast<int32_t>(OutdoorSource::Rest);
  TEST_ASSERT_TRUE(r.s.update(rest).ok());
  TEST_ASSERT_TRUE(b.build(r.s, kMac, BuildFlags{}).out_topic.empty());

  settings::EnvPatch off;
  off.out_src = static_cast<int32_t>(OutdoorSource::None);
  TEST_ASSERT_TRUE(r.s.update(off).ok());
  TEST_ASSERT_TRUE(b.build(r.s, kMac, BuildFlags{}).out_topic.empty());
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
  TEST_ASSERT_TRUE(r.s.update(ep).ok());
  settings::NetPatch np;
  np.hostname = "attic";
  TEST_ASSERT_TRUE(r.s.update(np).ok());
  settings::MqttPatch mp;
  mp.base_topic = "home/{host}/ac";
  mp.discovery = false;
  mp.env_interval_s = 60;
  TEST_ASSERT_TRUE(r.s.update(mp).ok());

  ConfigBuilder b;
  BuildFlags f;
  f.fw_version = "9";
  const MqttConfig& c = b.build(r.s, kMac, f);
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
  const MqttConfig& c = b.build(r.s, kMac, BuildFlags{});
  TEST_ASSERT_TRUE(c.altitude_m.has_value());
  TEST_ASSERT_EQUAL_FLOAT(-100.0f, *c.altitude_m);
}

void test_config_fw_version_is_cut_at_32() {
  Rig r(kMac);
  ConfigBuilder b;
  BuildFlags f;
  const std::string long_fw(50, 'v');
  f.fw_version = long_fw;
  check_sv(std::string(32, 'v'), b.build(r.s, kMac, f).fw_version);
}

void test_connection_and_change_detection() {
  Rig r(kMac);
  Connection none = ConfigBuilder::connection(r.s, kMac);
  TEST_ASSERT_FALSE(none.wanted());
  check_sv("hvac-abcd0e", none.client_id.view());

  settings::MqttPatch mp;
  mp.host = "broker.lan";
  mp.port = 8883;
  mp.user = "u";
  mp.password = "secret";
  TEST_ASSERT_TRUE(r.s.update(mp).ok());
  Connection a = ConfigBuilder::connection(r.s, kMac);
  TEST_ASSERT_TRUE(a.wanted());
  TEST_ASSERT_EQUAL_UINT16(8883, a.port);
  check_sv("broker.lan", a.host.view());
  check_sv("secret", a.password.view());
  TEST_ASSERT_TRUE(a == ConfigBuilder::connection(r.s, kMac));

  settings::MqttPatch topic_only;
  topic_only.base_topic = "other";
  TEST_ASSERT_TRUE(r.s.update(topic_only).ok());
  TEST_ASSERT_TRUE(a == ConfigBuilder::connection(r.s, kMac));

  settings::MqttPatch pw;
  pw.password = "secreT";
  TEST_ASSERT_TRUE(r.s.update(pw).ok());
  TEST_ASSERT_TRUE(a != ConfigBuilder::connection(r.s, kMac));

  settings::NetPatch np;
  np.hostname = "renamed";
  TEST_ASSERT_TRUE(r.s.update(np).ok());
  Connection renamed = ConfigBuilder::connection(r.s, kMac);
  check_sv("renamed", renamed.client_id.view());

  a.wipe();
  TEST_ASSERT_EQUAL_UINT32(0, a.password.view().size());
  TEST_ASSERT_EQUAL_UINT32(0, a.user.view().size());
}

}  // namespace

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_single_fragment_message);
  RUN_TEST(test_empty_payload_completes_immediately);
  RUN_TEST(test_fragments_are_joined);
  RUN_TEST(test_payload_with_nul_bytes_is_kept);
  RUN_TEST(test_oversize_keeps_marker_length);
  RUN_TEST(test_exact_limit_is_not_marked_oversize);
  RUN_TEST(test_continuation_without_start_is_dropped);
  RUN_TEST(test_gap_is_dropped);
  RUN_TEST(test_new_first_fragment_discards_incomplete_message);
  RUN_TEST(test_data_beyond_total_is_dropped);
  RUN_TEST(test_topic_boundary);
  RUN_TEST(test_too_long_topic_is_dropped_only_at_the_end);
  RUN_TEST(test_start_header_is_pure);
  RUN_TEST(test_config_defaults);
  RUN_TEST(test_outdoor_input_is_configured_only_for_the_mqtt_source);
  RUN_TEST(test_config_follows_settings);
  RUN_TEST(test_config_negative_altitude_is_set);
  RUN_TEST(test_config_fw_version_is_cut_at_32);
  RUN_TEST(test_connection_and_change_detection);
  return UNITY_END();
}
