#include <unity.h>

#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "e4m/product_events.hpp"
#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "mqtt_rig.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using namespace e4m::mqtt_test;
using e4m::fakes::MqttFakeTransport;

namespace {

bool is_discovery(const std::string& topic) {
  return topic.compare(0, 14, "homeassistant/") == 0;
}

size_t discovery_count(const Rig& r) {
  size_t n = 0;
  for (const auto& m : r.tx.published) n += is_discovery(m.topic);
  return n;
}

size_t first_discovery_op(const Rig& r) {
  for (size_t i = 0; i < r.tx.ops.size(); ++i)
    if (r.tx.ops[i].kind == MqttFakeTransport::Op::Kind::Publish &&
        is_discovery(r.tx.ops[i].msg.topic))
      return i;
  return MqttFakeTransport::npos;
}

size_t last_discovery_op(const Rig& r) {
  size_t last = MqttFakeTransport::npos;
  for (size_t i = 0; i < r.tx.ops.size(); ++i)
    if (r.tx.ops[i].kind == MqttFakeTransport::Op::Kind::Publish &&
        is_discovery(r.tx.ops[i].msg.topic))
      last = i;
  return last;
}

EnvReading bsec_like(uint64_t at_us) {
  EnvReading e = reading(22.0f, 40.0f, 100000.0f, at_us);
  e.gas_ohm = 150000.0f;
  e.iaq = 80.0f;
  e.static_iaq = 82.0f;
  e.co2eq_ppm = 600.0f;
  e.bvoc_ppm = 0.8f;
  e.gas_pct = 60.0f;
  e.iaq_accuracy = 3;
  e.valid_iaq = true;
  return e;
}

uint32_t ip(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  const uint8_t bytes[4] = {a, b, c, d};
  uint32_t v;
  memcpy(&v, bytes, 4);
  return v;
}

void test_connect_publishes_online_then_subscribes_then_discovery_then_states() {
  Rig r;
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.b.on_hvac_status(status(23.5f, true, 30));
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.b.on_net_up(ip(192, 168, 1, 20), -58);
  r.b.on_link(true);
  r.settle();

  TEST_ASSERT_TRUE(r.tx.ops.size() > 10);
  const auto& first = r.tx.ops[0];
  TEST_ASSERT_EQUAL(MqttFakeTransport::Op::Kind::Publish, first.kind);
  TEST_ASSERT_EQUAL_STRING(r.topic("availability").c_str(),
                           first.msg.topic.c_str());
  TEST_ASSERT_EQUAL_STRING("online", first.msg.payload.c_str());
  TEST_ASSERT_TRUE(first.msg.retain);
  TEST_ASSERT_EQUAL(1, first.msg.qos);

  TEST_ASSERT_EQUAL(3, r.tx.subscribed.size());
  size_t last_sub = 0;
  for (size_t i = 0; i < r.tx.ops.size(); ++i)
    if (r.tx.ops[i].kind == MqttFakeTransport::Op::Kind::Subscribe)
      last_sub = i;
  TEST_ASSERT_TRUE(last_sub > 0);
  TEST_ASSERT_TRUE(first_discovery_op(r) > last_sub);

  const size_t last_disc = last_discovery_op(r);
  for (const char* suffix :
       {"hvac/state", "env/availability", "sys/state"}) {
    const size_t idx = r.tx.first_op(r.topic(suffix));
    TEST_ASSERT_NOT_EQUAL_MESSAGE(MqttFakeTransport::npos, idx, suffix);
    TEST_ASSERT_TRUE_MESSAGE(idx > last_disc, suffix);
  }
  TEST_ASSERT_EQUAL(0, r.tx.first_op(r.topic("availability")));
}

void test_subscriptions_are_the_three_command_topics_at_qos1() {
  Rig r;
  r.connect(true);
  std::set<std::string> topics;
  for (const auto& s : r.tx.subscribed) {
    TEST_ASSERT_EQUAL(1, s.qos);
    topics.insert(s.topic);
  }
  TEST_ASSERT_EQUAL(3, topics.size());
  TEST_ASSERT_TRUE(topics.count(r.topic("hvac/set")));
  TEST_ASSERT_TRUE(topics.count(r.topic("hvac/remote_temp")));
  TEST_ASSERT_TRUE(topics.count(r.topic("sys/set")));
}

void test_discovery_is_spread_one_message_per_tick() {
  Rig r;
  r.b.on_link(true);
  size_t prev = 0;
  size_t ticks_with_discovery = 0;
  for (int i = 0; i < 100 && ticks_with_discovery < 30; ++i) {
    r.tick();
    const size_t now_count = discovery_count(r);
    TEST_ASSERT_TRUE_MESSAGE(now_count - prev <= 1, "more than one per tick");
    if (now_count > prev) ++ticks_with_discovery;
    // Nothing but availability/discovery until the pass is over.
    if (r.b.next_due_us() <= r.now() && now_count < kEntityCount) {
      TEST_ASSERT_EQUAL(0, r.count("hvac/state"));
      TEST_ASSERT_EQUAL(0, r.count("sys/state"));
    }
    prev = now_count;
    if (r.count("hvac/state") > 0) break;
  }
  TEST_ASSERT_EQUAL(kEntityCount, discovery_count(r));
  TEST_ASSERT_EQUAL(kEntityCount, ticks_with_discovery);
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
}

void test_first_tick_does_not_flood() {
  Rig r;
  r.b.on_link(true);
  r.tick();
  TEST_ASSERT_TRUE(discovery_count(r) <= 1);
  TEST_ASSERT_EQUAL(0, r.count("hvac/state"));
}

void test_all_entities_are_announced_with_the_bsec_config() {
  Rig r;
  r.cfg.altitude_m = 120.0f;
  r.b.configure(r.cfg);
  r.connect(true);
  size_t with_payload = 0;
  for (const auto& m : r.tx.published) {
    if (!is_discovery(m.topic)) continue;
    TEST_ASSERT_TRUE(m.retain);
    TEST_ASSERT_EQUAL(1, m.qos);
    with_payload += !m.payload.empty();
  }
  TEST_ASSERT_EQUAL(kEntityCount, with_payload);
}

void test_discovery_off_removes_entities_once_per_boot() {
  Rig r;
  r.cfg.discovery = false;
  r.b.configure(r.cfg);
  r.connect(true);
  TEST_ASSERT_EQUAL(kEntityCount, discovery_count(r));
  for (const auto& m : r.tx.published)
    if (is_discovery(m.topic)) TEST_ASSERT_TRUE(m.payload.empty());
  // States still flow.
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
  // A reconnect does not repeat the removals.
  r.b.on_link(false);
  r.tx.clear();
  r.connect(true);
  TEST_ASSERT_EQUAL(0, discovery_count(r));
}

void test_toggling_discovery_while_connected() {
  Rig r;
  r.connect();
  r.cfg.discovery = false;
  r.b.configure(r.cfg);
  r.settle();
  size_t removals = 0;
  for (const auto& m : r.tx.published)
    if (is_discovery(m.topic)) {
      TEST_ASSERT_TRUE(m.payload.empty());
      ++removals;
    }
  TEST_ASSERT_TRUE(removals > 0);
  r.tx.clear();
  r.cfg.discovery = true;
  r.b.configure(r.cfg);
  r.settle();
  TEST_ASSERT_EQUAL(removals, discovery_count(r));
  for (const auto& m : r.tx.published)
    if (is_discovery(m.topic)) TEST_ASSERT_FALSE(m.payload.empty());
}

void test_reconfigure_without_a_discovery_change_is_quiet() {
  Rig r;
  r.connect();
  r.b.configure(r.cfg);
  r.cfg.env_interval_s = 60;  // not part of any discovery document
  r.b.configure(r.cfg);
  r.settle();
  TEST_ASSERT_EQUAL(0, discovery_count(r));
}

void test_heat_support_change_reannounces_the_climate_only() {
  Rig r;
  r.connect();
  r.cfg.heat_supported = false;
  r.b.configure(r.cfg);
  r.settle();
  const auto* m = r.tx.last("homeassistant/climate/a1b2c3/climate/config");
  TEST_ASSERT_NOT_NULL(m);
  TEST_ASSERT_TRUE(m->payload.find("\"heat\"") == std::string::npos);
  TEST_ASSERT_TRUE(m->payload.find("fan_only") != std::string::npos);
}

void test_sensor_kind_event_changes_the_announced_env_entities() {
  Rig r;
  r.cfg.sensor_kind = SensorKind::None;
  r.b.configure(r.cfg);
  r.connect();
  r.b.on_sensor_present({true, SensorKind::Env4});
  r.settle();
  const auto* t = r.tx.last("homeassistant/sensor/a1b2c3/env_temperature/config");
  TEST_ASSERT_NOT_NULL(t);
  TEST_ASSERT_FALSE(t->payload.empty());
  // Already removed at connect: not sent again.
  TEST_ASSERT_NULL(r.tx.last("homeassistant/sensor/a1b2c3/env_gas/config"));
}

void test_a_reconfigure_keeps_the_sensor_kind_the_sensor_reported() {
  Rig r;
  r.cfg.sensor_kind = SensorKind::None;
  r.b.configure(r.cfg);
  r.connect();
  r.b.on_sensor_present({true, SensorKind::Env4});
  r.settle();
  r.tx.clear();
  r.cfg.altitude_m = 10.0f;  // unrelated change, kind stays Env4
  r.b.configure(r.cfg);
  r.settle();
  const auto* t = r.tx.last("homeassistant/sensor/a1b2c3/env_temperature/config");
  TEST_ASSERT_NOT_NULL(t);
  TEST_ASSERT_FALSE(t->payload.empty());
  const auto* sl = r.tx.last("homeassistant/sensor/a1b2c3/env_pressure_sl/config");
  TEST_ASSERT_NOT_NULL(sl);
  TEST_ASSERT_FALSE(sl->payload.empty());
}

void test_reconnect_repeats_the_whole_sequence() {
  Rig r;
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.connect();
  r.b.on_link(false);
  r.connect(true);
  TEST_ASSERT_EQUAL(0, r.tx.first_op(r.topic("availability")));
  TEST_ASSERT_EQUAL(3, r.tx.subscribed.size());
  TEST_ASSERT_EQUAL(kEntityCount - 1, discovery_count(r));  // sl: removed
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
  TEST_ASSERT_EQUAL(1, r.count("sys/state"));
  TEST_ASSERT_EQUAL(1, r.count("env/availability"));
}

void test_nothing_is_published_while_disconnected() {
  Rig r;
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.b.on_sensor_reading(reading(22.0f, 40.0f, 100000.0f, 0));
  r.b.on_net_up(ip(10, 0, 0, 2), -60);
  for (int i = 0; i < 10; ++i) {
    r.advance_s(100);
    r.tick();
  }
  TEST_ASSERT_TRUE(r.tx.ops.empty());
  TEST_ASSERT_EQUAL(UINT64_MAX, r.b.next_due_us());
}

void test_link_down_stops_publishing_immediately() {
  Rig r;
  r.connect();
  r.b.on_link(false);
  r.b.on_hvac_link(true);
  r.advance_s(100);
  r.settle();
  r.tick();
  TEST_ASSERT_TRUE(r.tx.ops.empty());
  TEST_ASSERT_EQUAL(UINT64_MAX, r.b.next_due_us());
}

void test_failed_online_blocks_the_rest_and_is_retried() {
  Rig r;
  r.tx.fail_all = true;
  r.b.on_link(true);
  r.tick();
  r.tick();
  TEST_ASSERT_TRUE(r.tx.ops.empty());
  TEST_ASSERT_TRUE(r.b.stats().publish_failures >= 2);
  TEST_ASSERT_TRUE(r.b.next_due_us() > r.now());
  r.tx.fail_all = false;
  r.advance(kRetryGapUs);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.tx.first_op(r.topic("availability")));
  TEST_ASSERT_EQUAL(1, r.count("availability"));
  TEST_ASSERT_EQUAL(3, r.tx.subscribed.size());
}

void test_failed_subscribe_is_retried_without_a_second_online() {
  Rig r;
  r.tx.fail_subscribe = true;
  r.b.on_link(true);
  r.tick();
  r.tick();
  TEST_ASSERT_EQUAL(1, r.count("availability"));
  TEST_ASSERT_EQUAL(0, discovery_count(r));
  r.advance(kRetryGapUs);
  r.tx.fail_subscribe = false;
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("availability"));
  TEST_ASSERT_EQUAL(3, r.tx.subscribed.size());
  TEST_ASSERT_EQUAL(kEntityCount, discovery_count(r));
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
}

void test_failed_discovery_publish_is_retried_and_nothing_is_lost() {
  Rig r;
  r.b.on_link(true);
  r.tick();
  r.tick();
  r.tx.fail_next = 3;
  for (int i = 0; i < 3; ++i) r.tick();
  r.advance(kRetryGapUs);
  r.settle();
  std::set<std::string> topics;
  for (const auto& m : r.tx.published)
    if (is_discovery(m.topic))
      TEST_ASSERT_TRUE_MESSAGE(topics.insert(m.topic).second, m.topic.c_str());
  TEST_ASSERT_EQUAL(kEntityCount, topics.size());
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
}

void test_a_failed_state_publish_during_connect_is_retried() {
  Rig r;
  r.b.on_link(true);
  r.tx.fail_topic = [&r](std::string_view t) {
    return t == r.topic("hvac/state");
  };
  r.settle();
  r.advance(kRetryGapUs);
  r.tick();
  TEST_ASSERT_EQUAL(0, r.count("hvac/state"));
  TEST_ASSERT_TRUE(r.b.next_due_us() > 0);
  r.tx.fail_topic = nullptr;
  r.advance(kRetryGapUs);
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
}

void test_qos_and_retain_table() {
  Rig r;
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.b.on_hvac_status(status(23.5f, true, 30));
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.b.on_sensor_reading(reading(22.0f, 40.0f, 100000.0f, 0));
  r.b.on_link(true);
  r.settle();
  r.msg("hvac/set", "{");
  r.msg("sys/set", R"({"debug":{"mqtt_log":true,"packets":true}})");
  r.settle();
  r.b.on_debug_log("hello");
  HvacPacket p{};
  p.len = 1;
  r.b.on_hvac_packet(p);
  struct Row {
    const char* suffix;
    uint8_t qos;
    bool retain;
  };
  const Row table[] = {
      {"availability", 1, true},     {"hvac/state", 0, true},
      {"hvac/result", 1, false},     {"env/availability", 1, true},
      {"env/state", 0, true},        {"sys/state", 0, true},
      {"debug/log", 0, false},       {"debug/packets", 0, false},
  };
  for (const Row& row : table) {
    const auto* m = r.last(row.suffix);
    TEST_ASSERT_NOT_NULL_MESSAGE(m, row.suffix);
    TEST_ASSERT_EQUAL_MESSAGE(row.qos, m->qos, row.suffix);
    TEST_ASSERT_EQUAL_MESSAGE(row.retain, m->retain, row.suffix);
  }
}

void test_lwt_matches_the_availability_topic() {
  Rig r;
  const Lwt l = r.b.lwt();
  TEST_ASSERT_EQUAL_STRING(r.topic("availability").c_str(),
                           std::string(l.topic).c_str());
  TEST_ASSERT_EQUAL_STRING("offline", std::string(l.payload).c_str());
  TEST_ASSERT_EQUAL(1, l.qos);
  TEST_ASSERT_TRUE(l.retain);
}

void test_idle_ticks_publish_nothing_and_heartbeats_stay_on_schedule() {
  Rig r;
  r.connect();
  for (int i = 0; i < 600; ++i) {
    r.advance_s(1);
    r.tick();
  }
  TEST_ASSERT_EQUAL(10, r.count("hvac/state"));
  TEST_ASSERT_EQUAL(10, r.count("sys/state"));
  TEST_ASSERT_EQUAL(0, discovery_count(r));
  TEST_ASSERT_EQUAL(0, r.count("env/state"));
}

void test_large_clock_values_do_not_overflow() {
  Rig r;
  r.clock.advance_us(0xFFFFFFFFFFull * 4000);  // years of uptime
  r.connect();
  r.advance_s(60);
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
  TEST_ASSERT_TRUE(r.b.next_due_us() > r.now());
}

// ---- sys/state ---------------------------------------------------------

void test_sys_state_published_on_connect_with_everything_known() {
  Rig r;
  r.sys.info = {182000, "power_on"};
  r.b.on_net_up(ip(192, 168, 1, 20), -58);
  r.advance_s(86400);
  r.connect(true);
  TEST_ASSERT_EQUAL(1, r.count("sys/state"));
  TEST_ASSERT_EQUAL_STRING(
      R"({"fw":"1.0.0","ip":"192.168.1.20","rssi":-58,"uptime_s":86400,)"
      R"("heap_free":182000,"reset":"power_on"})",
      r.last("sys/state")->payload.c_str());
}

void test_sys_state_every_60_s_and_on_ip_change() {
  Rig r;
  r.b.on_net_up(ip(192, 168, 1, 20), -58);
  r.connect();
  r.advance_s(59);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("sys/state"));
  r.advance_s(1);
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("sys/state"));
  TEST_ASSERT_NOT_NULL(strstr(r.last("sys/state")->payload.c_str(), "\"uptime_s\":60"));

  r.advance_s(5);
  r.b.on_net_up(ip(192, 168, 1, 20), -70);  // same IP: not a trigger
  r.b.on_rssi(-71);
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("sys/state"));
  r.b.on_net_up(ip(10, 1, 2, 3), -70);  // IP changed
  r.settle();
  TEST_ASSERT_EQUAL(2, r.count("sys/state"));
  TEST_ASSERT_NOT_NULL(strstr(r.last("sys/state")->payload.c_str(), "\"ip\":\"10.1.2.3\""));
  TEST_ASSERT_NOT_NULL(strstr(r.last("sys/state")->payload.c_str(), "\"rssi\":-70"));
  // The change restarted the 60 s cycle.
  r.advance_s(59);
  r.settle();
  TEST_ASSERT_EQUAL(2, r.count("sys/state"));
  r.advance_s(1);
  r.settle();
  TEST_ASSERT_EQUAL(3, r.count("sys/state"));
}

void test_sys_state_reflects_live_heap_and_reset_from_the_port() {
  Rig r;
  r.connect();
  r.sys.info = {123456, "software"};
  r.advance_s(60);
  r.settle();
  TEST_ASSERT_NOT_NULL(strstr(r.last("sys/state")->payload.c_str(), "\"heap_free\":123456"));
  TEST_ASSERT_NOT_NULL(strstr(r.last("sys/state")->payload.c_str(), "\"reset\":\"software\""));
}

void test_sys_state_without_network_info_omits_ip_and_rssi() {
  Rig r;
  r.b.on_net_up(ip(1, 2, 3, 4), -50);
  r.b.on_net_down();
  r.connect(true);
  const std::string s = r.last("sys/state")->payload;
  TEST_ASSERT_TRUE(s.find("\"ip\"") == std::string::npos);
  TEST_ASSERT_TRUE(s.find("rssi") == std::string::npos);
}

// ---- configuration ---------------------------------------------------------

void test_bad_configs_are_rejected_and_the_old_one_stays() {
  Rig r;
  r.connect();
  MqttConfig bad = r.cfg;
  bad.base_topic_template = "/leading";
  TEST_ASSERT_EQUAL(ConfigStatus::BadBaseTopic, r.b.configure(bad));
  bad = r.cfg;
  bad.base_topic_template = "a/#";
  TEST_ASSERT_EQUAL(ConfigStatus::BadBaseTopic, r.b.configure(bad));
  bad = r.cfg;
  bad.hostname = "Bad Host";
  TEST_ASSERT_EQUAL(ConfigStatus::BadHostname, r.b.configure(bad));
  bad = r.cfg;
  bad.node_id = "xyz123";
  TEST_ASSERT_EQUAL(ConfigStatus::BadNodeId, r.b.configure(bad));
  bad.node_id = "a1b2c";
  TEST_ASSERT_EQUAL(ConfigStatus::BadNodeId, r.b.configure(bad));
  bad.node_id = "a1b2c3d";
  TEST_ASSERT_EQUAL(ConfigStatus::BadNodeId, r.b.configure(bad));
  TEST_ASSERT_TRUE(r.b.valid());
  TEST_ASSERT_FALSE(r.b.reconnect_required());
  TEST_ASSERT_EQUAL_STRING(kBase, r.b.topics().base.c_str());
  r.advance_s(60);
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
}

void test_unconfigured_bridge_with_a_bad_first_config_stays_inert() {
  fakes::MqttFakeTransport tx;
  fakes::MqttFakeSink sink;
  fakes::MqttFakeSysInfo sys;
  Bridge b(tx, sink, sink, sys);
  MqttConfig cfg;
  cfg.hostname = "ok";
  cfg.node_id = "000000";
  cfg.base_topic_template = "a/{nope}";
  TEST_ASSERT_EQUAL(ConfigStatus::BadBaseTopic, b.configure(cfg));
  TEST_ASSERT_FALSE(b.valid());
  b.on_link(true);
  b.tick(1);
  b.tick(10000000000u);
  TEST_ASSERT_TRUE(tx.ops.empty());
  TEST_ASSERT_EQUAL(UINT64_MAX, b.next_due_us());
}

void test_bad_discovery_prefix_only_turns_discovery_off() {
  Rig r;
  r.cfg.discovery_prefix = "bad prefix/#";
  TEST_ASSERT_EQUAL(ConfigStatus::BadDiscoveryPrefix, r.b.configure(r.cfg));
  TEST_ASSERT_TRUE(r.b.valid());
  r.connect(true);
  TEST_ASSERT_EQUAL(0, discovery_count(r));
  for (const auto& m : r.tx.published)
    TEST_ASSERT_TRUE_MESSAGE(m.topic.compare(0, 3, "bad") != 0, m.topic.c_str());
  TEST_ASSERT_EQUAL(1, r.count("hvac/state"));
}

void test_custom_prefix_and_template_are_used() {
  Rig r;
  r.cfg.discovery_prefix = "ha/disc";
  r.cfg.base_topic_template = "home/{host}/hp";
  r.b.configure(r.cfg);
  r.connect(true);
  TEST_ASSERT_NOT_NULL(r.tx.last("home/hvac-a1b2c3/hp/availability"));
  TEST_ASSERT_NOT_NULL(r.tx.last("ha/disc/climate/a1b2c3/climate/config"));
  TEST_ASSERT_NULL(r.tx.last("e4m/hvac-a1b2c3/availability"));
  Doc d;
  TEST_ASSERT_TRUE(parse_into(d, r.tx.last("ha/disc/climate/a1b2c3/climate/config")->payload));
  char buf[64];
  const auto u = d.root().get("~").unescape(buf, sizeof buf);
  TEST_ASSERT_EQUAL_STRING("home/hvac-a1b2c3/hp", std::string(buf, u.size).c_str());
}

void test_base_topic_change_while_connected_requires_a_reconnect() {
  Rig r;
  r.connect();
  r.cfg.base_topic_template = "other/{host}";
  TEST_ASSERT_EQUAL(ConfigStatus::Ok, r.b.configure(r.cfg));
  TEST_ASSERT_TRUE(r.b.reconnect_required());
  TEST_ASSERT_EQUAL(UINT64_MAX, r.b.next_due_us());
  r.advance_s(100);
  r.b.on_hvac_link(true);
  r.tick();
  TEST_ASSERT_TRUE(r.tx.ops.empty());  // nothing under a half-applied config
  r.b.on_link(false);
  TEST_ASSERT_FALSE(r.b.reconnect_required());
  r.connect(true);
  TEST_ASSERT_EQUAL_STRING("online", r.tx.last("other/hvac-a1b2c3/availability")->payload.c_str());
}

void test_hostname_change_while_connected_requires_a_reconnect() {
  Rig r;
  r.connect();
  r.cfg.hostname = "newname";
  r.b.configure(r.cfg);
  TEST_ASSERT_TRUE(r.b.reconnect_required());  // the client id changes
}

void test_a_long_firmware_version_is_cut_not_overflowed() {
  Rig r;
  r.cfg.fw_version = "1.2.3-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  r.b.configure(r.cfg);
  r.connect(true);
  Doc d;
  TEST_ASSERT_TRUE(parse_into(d, r.last("sys/state")->payload));
  char buf[64];
  const auto u = d.root().get("fw").unescape(buf, sizeof buf);
  TEST_ASSERT_EQUAL(32, u.size);
  const auto* c = r.tx.last("homeassistant/climate/a1b2c3/climate/config");
  TEST_ASSERT_NOT_NULL(c);
  TEST_ASSERT_TRUE(c->payload.size() <= kMaxDiscoveryPayload);
}

// ---- debug streams ---------------------------------------------------------

void test_debug_log_only_when_enabled_and_bounded() {
  Rig r;
  r.connect();
  r.b.on_debug_log("dropped");
  TEST_ASSERT_EQUAL(0, r.count("debug/log"));
  r.b.set_debug_flags(true, false);
  r.b.on_debug_log("line one");
  TEST_ASSERT_EQUAL(1, r.count("debug/log"));
  TEST_ASSERT_EQUAL_STRING("line one", r.last("debug/log")->payload.c_str());
  r.b.on_debug_log(std::string(1000, 'x'));
  TEST_ASSERT_EQUAL(256, r.last("debug/log")->payload.size());
  r.b.set_debug_flags(false, false);
  r.b.on_debug_log("off again");
  TEST_ASSERT_EQUAL(2, r.count("debug/log"));
}

void test_debug_packets_document() {
  Rig r;
  r.connect();
  HvacPacket p{};
  p.dir = PacketDir::Rx;
  p.len = 3;
  p.data[0] = 0xFC;
  p.data[1] = 0x62;
  p.data[2] = 0x01;
  p.t_us = 5000000;
  r.b.on_hvac_packet(p);
  TEST_ASSERT_EQUAL(0, r.count("debug/packets"));
  r.b.set_debug_flags(false, true);
  r.b.on_hvac_packet(p);
  TEST_ASSERT_EQUAL_STRING(R"({"dir":"rx","hex":"fc 62 01","t":5000})",
                           r.last("debug/packets")->payload.c_str());
}

void test_debug_streams_are_silent_before_the_connect_sequence_ends() {
  Rig r;
  r.b.set_debug_flags(true, true);
  r.b.on_debug_log("early");
  HvacPacket p{};
  p.len = 1;
  r.b.on_hvac_packet(p);
  TEST_ASSERT_TRUE(r.tx.ops.empty());
  r.b.on_link(true);
  r.tick();
  r.b.on_debug_log("still early");
  TEST_ASSERT_EQUAL(0, r.count("debug/log"));
}

// ---- secrets and key whitelist ---------------------------------------------

bool key_allowed(const std::string& k) {
  static const char* kAllowed[] = {
      // hvac/state
      "link", "power", "mode", "setpoint", "fan", "vane", "wide_vane", "isee",
      "room_temp", "operating", "compressor_hz", "remote_active", "stale",
      // hvac/result
      "id", "ok", "error",
      // env/state
      "schema", "seq", "ts", "uptime_s", "temperature", "humidity", "pressure",
      "pressure_sl", "dew_point", "abs_humidity", "gas_kohm", "iaq",
      "static_iaq", "iaq_accuracy", "co2eq", "bvoc", "gas_pct", "valid",
      "climate",
      // sys/state
      "fw", "ip", "rssi", "heap_free", "reset",
      // debug/packets
      "dir", "hex", "t"};
  for (const char* a : kAllowed)
    if (k == a) return true;
  return false;
}

void test_no_secret_and_only_whitelisted_keys_are_ever_published() {
  Rig r;
  r.cfg.altitude_m = 50.0f;
  r.b.configure(r.cfg);
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.b.on_hvac_status(status(23.5f, true, 30, true));
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.b.on_time_synced(1700000000, 0);
  r.b.on_net_up(ip(192, 168, 1, 20), -58);
  r.b.set_debug_flags(true, true);
  r.b.on_link(true);
  r.settle();
  r.b.on_sensor_reading(bsec_like(r.now()));
  r.msg("hvac/set", R"({"password":"hunter2","power":"on"})");
  r.msg("hvac/set", "{");
  r.msg("sys/set", R"({"psk":"hunter2"})");
  r.settle();
  r.advance_s(30);
  r.b.on_sensor_reading(bsec_like(r.now()));
  r.b.on_hvac_status(status(20.0f, false, 0));
  r.b.on_sensor_present({false, SensorKind::Bme688});
  r.b.on_debug_log("a log line");
  r.settle();
  r.advance_s(120);
  r.settle();

  for (const auto& m : r.tx.published) {
    for (const char* bad : {"password", "passwd", "psk", "secret", "token",
                            "credential", "hunter2"}) {
      TEST_ASSERT_TRUE_MESSAGE(m.topic.find(bad) == std::string::npos, bad);
      TEST_ASSERT_TRUE_MESSAGE(m.payload.find(bad) == std::string::npos, bad);
    }
    if (is_discovery(m.topic) || m.topic == r.topic("availability") ||
        m.topic == r.topic("env/availability") ||
        m.topic == r.topic("debug/log") || m.payload.empty()) {
      continue;
    }
    Doc d;
    TEST_ASSERT_TRUE_MESSAGE(parse_into(d, m.payload), m.topic.c_str());
    for (const json::Member mem : d.root().members()) {
      char key[64];
      const auto u = mem.key.unescape(key, sizeof key);
      TEST_ASSERT_TRUE_MESSAGE(key_allowed(std::string(key, u.size)), key);
    }
  }
}

// ---------------------------------------------------------- planned reboot

void test_rebooting_publishes_retained_offline_and_then_stays_quiet() {
  Rig r;
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.connect();
  r.b.on_rebooting();
  r.settle();
  TEST_ASSERT_EQUAL_UINT32(1, r.tx.published.size());
  const auto* m = r.last("availability");
  TEST_ASSERT_NOT_NULL(m);
  TEST_ASSERT_EQUAL_STRING("offline", m->payload.c_str());
  TEST_ASSERT_EQUAL_UINT8(1, m->qos);
  TEST_ASSERT_TRUE(m->retain);
  // Nothing is due, whatever else happens before the restart.
  TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, r.b.next_due_us());
  r.b.on_hvac_status(status(25.0f, true, 40));
  r.b.on_hvac_link(false);
  r.advance_s(300);
  r.tick();
  TEST_ASSERT_EQUAL_UINT32(1, r.tx.published.size());
}

void test_rebooting_before_the_online_message_goes_straight_to_offline() {
  Rig r;
  r.b.on_link(true);  // not ticked yet: phase Online
  r.b.on_rebooting();
  r.settle();
  TEST_ASSERT_EQUAL_UINT32(1, r.tx.published.size());
  TEST_ASSERT_EQUAL_STRING("offline", r.last("availability")->payload.c_str());
  TEST_ASSERT_EQUAL_UINT32(0, r.tx.subscribed.size());
}

void test_rebooting_retries_a_refused_publish() {
  Rig r;
  r.connect();
  r.tx.fail_next = 2;
  r.b.on_rebooting();
  r.tick();
  TEST_ASSERT_EQUAL_UINT32(0, r.tx.published.size());
  TEST_ASSERT_EQUAL_UINT64(r.now() + kRetryGapUs, r.b.next_due_us());
  r.advance(kRetryGapUs);
  r.tick();
  TEST_ASSERT_EQUAL_UINT32(0, r.tx.published.size());
  r.advance(kRetryGapUs);
  r.tick();
  TEST_ASSERT_EQUAL_UINT32(1, r.tx.published.size());
  TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, r.b.next_due_us());
}

void test_rebooting_without_a_link_publishes_nothing_until_it_connects() {
  Rig r;
  r.b.on_rebooting();
  r.tick();
  TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, r.b.next_due_us());
  TEST_ASSERT_EQUAL_UINT32(0, r.tx.published.size());
  // A reconnect just before the restart: only the truthful `offline`.
  r.b.on_link(true);
  r.settle();
  TEST_ASSERT_EQUAL_UINT32(1, r.tx.published.size());
  TEST_ASSERT_EQUAL_STRING("offline", r.last("availability")->payload.c_str());
  TEST_ASSERT_EQUAL_UINT32(0, r.tx.subscribed.size());
}

void test_a_reconnect_after_rebooting_never_says_online_again() {
  Rig r;
  r.connect();
  r.b.on_rebooting();
  r.settle();
  r.tx.clear();
  r.b.on_link(false);
  r.b.on_link(true);
  r.settle();
  TEST_ASSERT_EQUAL_UINT32(0, r.tx.published.size());
  TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, r.b.next_due_us());
}

void test_commands_are_ignored_while_rebooting() {
  Rig r;
  r.connect();
  r.b.on_rebooting();
  r.settle();
  r.msg("hvac/set", "{\"power\":\"off\"}");
  r.msg("sys/set", "{\"reboot\":true}");
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.hvac.size());
  TEST_ASSERT_EQUAL_INT(0, r.sink.reboots);
}

void test_rebooting_twice_publishes_once() {
  Rig r;
  r.connect();
  r.b.on_rebooting();
  r.settle();
  r.b.on_rebooting();
  r.settle();
  TEST_ASSERT_EQUAL_UINT32(1, r.tx.published.size());
}

// The restart did not happen (the factory reset failed): back to normal.
void test_a_cancelled_reboot_announces_online_again_and_resumes() {
  Rig r;
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.connect();
  r.b.on_rebooting();
  r.settle();
  TEST_ASSERT_EQUAL_STRING("offline", r.last("availability")->payload.c_str());
  r.tx.clear();
  r.b.on_reboot_cancelled();
  TEST_ASSERT_FALSE(r.b.rebooting());
  r.settle();
  TEST_ASSERT_EQUAL_STRING("online", r.last("availability")->payload.c_str());
  TEST_ASSERT_TRUE(r.last("availability")->retain);
  TEST_ASSERT_NOT_NULL(r.last("hvac/state"));  // state follows online again
  TEST_ASSERT_EQUAL_UINT32(3, r.tx.subscribed.size());
  r.msg("hvac/set", "{\"power\":\"off\"}");
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.hvac.size());  // commands work again
}

void test_cancelling_without_a_reboot_changes_nothing() {
  Rig r;
  r.connect();
  r.b.on_reboot_cancelled();
  r.settle();
  TEST_ASSERT_EQUAL_UINT32(0, r.tx.published.size());
}

void test_cancelled_reboot_before_the_offline_went_out_stays_consistent() {
  Rig r;
  r.connect();
  r.tx.fail_next = 1;
  r.b.on_rebooting();
  r.tick();  // refused
  r.b.on_reboot_cancelled();
  r.advance(kRetryGapUs);
  r.settle();
  TEST_ASSERT_EQUAL_STRING("online", r.last("availability")->payload.c_str());
}

// The connect sequence, a state change and a reboot, started where a 32 bit
// millisecond or a signed 64 bit microsecond counter wraps: the publishes
// must be the same as from zero.
std::string run_sequence(uint64_t start) {
  Rig r;
  r.clock.advance_us(start);
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.b.on_hvac_status(status(23.5f, true, 30));
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.b.on_net_up(ip(192, 168, 1, 20), -58);
  r.b.on_link(true);
  r.settle();
  std::string trace;
  auto note = [&] {
    for (const auto& m : r.tx.published) {
      // uptime_s is the clock itself: it differs by design with the offset.
      const bool sys = m.topic.size() > 9 &&
                       m.topic.compare(m.topic.size() - 9, 9, "sys/state") == 0;
      trace += m.topic + "|" + (sys ? std::string() : m.payload) + "|" +
               std::to_string(m.qos) + (m.retain ? "r" : "-") + "\n";
    }
    trace += "due=" +
             (r.b.next_due_us() == UINT64_MAX
                  ? std::string("never")
                  : std::to_string(r.b.next_due_us() - r.now())) +
             "\n";
    r.tx.clear();
  };
  note();
  for (int i = 0; i < 130; ++i) {  // two heartbeats and a few state updates
    r.advance_s(1);
    if (i % 17 == 0) r.b.on_hvac_status(status(23.5f + i / 17, i % 2 == 0, 30));
    r.b.on_rssi(static_cast<int8_t>(-50 - i));
    r.settle();
  }
  note();
  r.b.on_rebooting();
  r.settle();
  note();
  return trace;
}

void test_publish_timeline_is_identical_across_clock_boundaries() {
  const std::string base = run_sequence(0);
  TEST_ASSERT_TRUE(base.find("offline") != std::string::npos);
  const uint64_t ms32 = (uint64_t{1} << 32) * 1000u;
  for (uint64_t start : {ms32 - 3 * kSec, ms32 - 60 * kSec, ms32 - 100 * kSec,
                         (uint64_t{1} << 63) - 3 * kSec, (uint64_t{1} << 63) - 70 * kSec}) {
    TEST_ASSERT_EQUAL_STRING(base.c_str(), run_sequence(start).c_str());
  }
}

}  // namespace

void run_lifecycle_tests() {
  RUN_TEST(test_connect_publishes_online_then_subscribes_then_discovery_then_states);
  RUN_TEST(test_subscriptions_are_the_three_command_topics_at_qos1);
  RUN_TEST(test_discovery_is_spread_one_message_per_tick);
  RUN_TEST(test_first_tick_does_not_flood);
  RUN_TEST(test_all_entities_are_announced_with_the_bsec_config);
  RUN_TEST(test_discovery_off_removes_entities_once_per_boot);
  RUN_TEST(test_toggling_discovery_while_connected);
  RUN_TEST(test_reconfigure_without_a_discovery_change_is_quiet);
  RUN_TEST(test_heat_support_change_reannounces_the_climate_only);
  RUN_TEST(test_sensor_kind_event_changes_the_announced_env_entities);
  RUN_TEST(test_a_reconfigure_keeps_the_sensor_kind_the_sensor_reported);
  RUN_TEST(test_reconnect_repeats_the_whole_sequence);
  RUN_TEST(test_nothing_is_published_while_disconnected);
  RUN_TEST(test_link_down_stops_publishing_immediately);
  RUN_TEST(test_failed_online_blocks_the_rest_and_is_retried);
  RUN_TEST(test_failed_subscribe_is_retried_without_a_second_online);
  RUN_TEST(test_failed_discovery_publish_is_retried_and_nothing_is_lost);
  RUN_TEST(test_a_failed_state_publish_during_connect_is_retried);
  RUN_TEST(test_qos_and_retain_table);
  RUN_TEST(test_lwt_matches_the_availability_topic);
  RUN_TEST(test_idle_ticks_publish_nothing_and_heartbeats_stay_on_schedule);
  RUN_TEST(test_large_clock_values_do_not_overflow);
  RUN_TEST(test_sys_state_published_on_connect_with_everything_known);
  RUN_TEST(test_sys_state_every_60_s_and_on_ip_change);
  RUN_TEST(test_sys_state_reflects_live_heap_and_reset_from_the_port);
  RUN_TEST(test_sys_state_without_network_info_omits_ip_and_rssi);
  RUN_TEST(test_bad_configs_are_rejected_and_the_old_one_stays);
  RUN_TEST(test_unconfigured_bridge_with_a_bad_first_config_stays_inert);
  RUN_TEST(test_bad_discovery_prefix_only_turns_discovery_off);
  RUN_TEST(test_custom_prefix_and_template_are_used);
  RUN_TEST(test_base_topic_change_while_connected_requires_a_reconnect);
  RUN_TEST(test_hostname_change_while_connected_requires_a_reconnect);
  RUN_TEST(test_a_long_firmware_version_is_cut_not_overflowed);
  RUN_TEST(test_debug_log_only_when_enabled_and_bounded);
  RUN_TEST(test_debug_packets_document);
  RUN_TEST(test_debug_streams_are_silent_before_the_connect_sequence_ends);
  RUN_TEST(test_no_secret_and_only_whitelisted_keys_are_ever_published);
  RUN_TEST(test_rebooting_publishes_retained_offline_and_then_stays_quiet);
  RUN_TEST(test_rebooting_before_the_online_message_goes_straight_to_offline);
  RUN_TEST(test_rebooting_retries_a_refused_publish);
  RUN_TEST(test_rebooting_without_a_link_publishes_nothing_until_it_connects);
  RUN_TEST(test_a_reconnect_after_rebooting_never_says_online_again);
  RUN_TEST(test_commands_are_ignored_while_rebooting);
  RUN_TEST(test_rebooting_twice_publishes_once);
  RUN_TEST(test_a_cancelled_reboot_announces_online_again_and_resumes);
  RUN_TEST(test_cancelling_without_a_reboot_changes_nothing);
  RUN_TEST(test_cancelled_reboot_before_the_offline_went_out_stays_consistent);
  RUN_TEST(test_publish_timeline_is_identical_across_clock_boundaries);
}
