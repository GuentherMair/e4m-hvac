#include <unity.h>

#include <string>

#include "e4m/product_events.hpp"
#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "e4m/mqtt_bridge/product_commands.hpp"
#include "mqtt_rig.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using namespace e4m::mqtt_test;

namespace {

std::string result_json(uint32_t id, bool ok, const char* err = nullptr) {
  std::string s = "{\"id\":" + std::to_string(id) +
                  (ok ? ",\"ok\":true" : ",\"ok\":false");
  if (err) s += std::string(",\"error\":\"") + err + "\"";
  return s + "}";
}

void test_valid_hvac_set_reaches_the_sink_with_mqtt_origin() {
  Rig r;
  r.connect();
  r.msg("hvac/set", R"({"power":"on","mode":"heat","setpoint":21})");
  TEST_ASSERT_EQUAL(1, r.sink.hvac.size());
  const HvacSetCmd& c = r.sink.hvac[0];
  TEST_ASSERT_EQUAL(CmdOrigin::Mqtt, c.origin);
  TEST_ASSERT_TRUE(c.cmd_id >= kMqttCmdIdBase);
  TEST_ASSERT_EQUAL(Power::On, *c.patch.power);
  TEST_ASSERT_EQUAL(Mode::Heat, *c.patch.mode);
  TEST_ASSERT_EQUAL_FLOAT(21.0f, *c.patch.setpoint_c);
  TEST_ASSERT_FALSE(c.patch.fan.has_value());
  TEST_ASSERT_EQUAL(1, r.b.stats().hvac_set_accepted);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));  // result comes from hvac
}

void test_command_ids_increase_and_are_unique() {
  Rig r;
  r.connect();
  for (int i = 0; i < 5; ++i) r.msg("hvac/set", R"({"fan":"2"})");
  r.msg("hvac/set", R"({"fan":"bogus"})");
  r.msg("hvac/set", R"({"fan":"3"})");
  TEST_ASSERT_EQUAL(6, r.sink.hvac.size());
  for (size_t i = 1; i < r.sink.hvac.size(); ++i) {
    TEST_ASSERT_TRUE(r.sink.hvac[i].cmd_id > r.sink.hvac[i - 1].cmd_id);
  }
  // The rejected message consumed an id too (its result carries it).
  TEST_ASSERT_EQUAL(r.sink.hvac[4].cmd_id + 2, r.sink.hvac[5].cmd_id);
}

void test_retained_commands_are_ignored_entirely() {
  Rig r;
  r.connect();
  r.msg("hvac/set", R"({"power":"on"})", true);
  r.msg("hvac/remote_temp", "21.5", true);
  r.msg("hvac/remote_temp", "", true);
  r.msg("sys/set", R"({"reboot":true})", true);
  r.msg("sys/set", R"({"debug":{"mqtt_log":true,"packets":true}})", true);
  r.msg("hvac/set", "not json at all", true);
  r.msg("sys/set", R"({"reboot":1})", true);
  TEST_ASSERT_EQUAL(0, r.sink.hvac.size());
  TEST_ASSERT_EQUAL(0, r.sink.remote.size());
  TEST_ASSERT_EQUAL(0, r.sink.reboots);
  TEST_ASSERT_EQUAL(0, r.sink.debug.size());
  TEST_ASSERT_FALSE(r.b.debug_mqtt_log());
  TEST_ASSERT_EQUAL(7, r.b.stats().retained_ignored);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));  // not even a reject result
}

void test_retained_reboot_never_reboots_across_reconnects() {
  Rig r;
  for (int i = 0; i < 3; ++i) {
    r.b.on_link(true);
    r.settle();
    // The broker replays the retained message right after the subscribe.
    r.msg("sys/set", R"({"reboot":true})", true);
    r.b.on_link(false);
  }
  TEST_ASSERT_EQUAL(0, r.sink.reboots);
}

void test_oversize_payload_is_dropped_and_counted() {
  Rig r;
  r.connect();
  std::string ok = R"({"fan":"2"})";
  ok.resize(512, ' ');  // exactly the limit, padded with whitespace
  r.msg("hvac/set", ok);
  TEST_ASSERT_EQUAL(1, r.sink.hvac.size());
  std::string big = ok + " ";
  r.msg("hvac/set", big);
  r.msg("sys/set", std::string(513, ' '));
  r.msg("hvac/remote_temp", std::string(600, '1'));
  TEST_ASSERT_EQUAL(1, r.sink.hvac.size());
  TEST_ASSERT_EQUAL(0, r.sink.remote.size());
  TEST_ASSERT_EQUAL(3, r.b.stats().oversize_dropped);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));  // dropped, not answered
}

// The owning task logs one line per 10 s at most, with the number of drops
// only (never payload text); drops in between are not lost.
void test_oversize_notices_are_rate_limited_and_lossless() {
  Rig r;
  r.connect();
  const std::string big(kMaxCommandBytes + 1, ' ');
  TEST_ASSERT_EQUAL_UINT32(0, r.b.take_oversize_notice(r.now()));
  r.msg("hvac/set", big);
  r.msg("sys/set", big);
  TEST_ASSERT_EQUAL_UINT32(2, r.b.take_oversize_notice(r.now()));
  TEST_ASSERT_EQUAL_UINT32(0, r.b.take_oversize_notice(r.now()));  // nothing new
  r.msg("hvac/remote_temp", big);
  r.advance(kOversizeNoticeGapUs - 1);
  TEST_ASSERT_EQUAL_UINT32(0, r.b.take_oversize_notice(r.now()));  // too soon
  r.msg("hvac/set", big);
  r.advance(1);
  TEST_ASSERT_EQUAL_UINT32(2, r.b.take_oversize_notice(r.now()));  // both
  TEST_ASSERT_EQUAL_UINT32(0, r.b.take_oversize_notice(r.now()));
  TEST_ASSERT_EQUAL(4, r.b.stats().oversize_dropped);  // the counter is total
  r.msg("hvac/set", big);
  r.advance(kOversizeNoticeGapUs);
  TEST_ASSERT_EQUAL_UINT32(1, r.b.take_oversize_notice(r.now()));
}

void test_only_oversize_drops_make_a_notice() {
  Rig r;
  r.connect();
  r.msg("hvac/set", R"({"fan":"9"})");        // rejected, not oversize
  r.msg("nowhere", std::string(600, ' '));     // unknown topic
  r.msg("hvac/set", std::string(600, ' '), true);  // retained: ignored
  r.advance(kOversizeNoticeGapUs * 3);
  TEST_ASSERT_EQUAL_UINT32(0, r.b.take_oversize_notice(r.now()));
  TEST_ASSERT_EQUAL(0, r.b.stats().oversize_dropped);
}

void test_invalid_message_is_answered_with_its_id() {
  Rig r;
  r.connect();
  r.msg("hvac/set", R"({"fan":9})");
  r.msg("hvac/set", "{");
  r.msg("hvac/set", "[]");
  r.msg("hvac/set", "{}");
  TEST_ASSERT_EQUAL(0, r.sink.hvac.size());
  TEST_ASSERT_EQUAL(4, r.b.stats().hvac_set_rejected);
  r.settle();
  TEST_ASSERT_EQUAL(4, r.count("hvac/result"));
  std::string seen[4];
  size_t n = 0;
  for (const auto& m : r.tx.published) {
    if (m.topic != r.topic("hvac/result")) continue;
    TEST_ASSERT_FALSE(m.retain);
    TEST_ASSERT_EQUAL(1, m.qos);
    seen[n++] = m.payload;
  }
  const uint32_t id0 = kMqttCmdIdBase;
  TEST_ASSERT_EQUAL_STRING(result_json(id0, false, "invalid").c_str(),
                           seen[0].c_str());
  TEST_ASSERT_EQUAL_STRING(result_json(id0 + 1, false, "json").c_str(),
                           seen[1].c_str());
  TEST_ASSERT_EQUAL_STRING(result_json(id0 + 2, false, "invalid").c_str(),
                           seen[2].c_str());
  TEST_ASSERT_EQUAL_STRING(result_json(id0 + 3, false, "invalid").c_str(),
                           seen[3].c_str());
}

void test_whole_message_is_rejected_when_one_value_is_bad() {
  Rig r;
  r.connect();
  r.msg("hvac/set", R"({"power":"on","mode":"cool","setpoint":"22"})");
  TEST_ASSERT_EQUAL(0, r.sink.hvac.size());
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("hvac/result"));
}

void test_hvac_results_map_to_the_documented_errors() {
  struct Case {
    CmdResult result;
    CmdReason reason;
    bool ok;
    const char* err;
  };
  const Case cases[] = {
      {CmdResult::Applied, CmdReason::None, true, nullptr},
      {CmdResult::Rejected, CmdReason::Range, false, "range"},
      {CmdResult::Rejected, CmdReason::Unsupported, false, "unsupported"},
      {CmdResult::Rejected, CmdReason::Invalid, false, "invalid"},
      {CmdResult::Failed, CmdReason::Link, false, "link"},
      {CmdResult::Failed, CmdReason::Timeout, false, "timeout"},
      {CmdResult::Failed, CmdReason::Mismatch, false, "mismatch"},
  };
  for (const Case& c : cases) {
    Rig r;
    r.connect();
    r.msg("hvac/set", R"({"setpoint":22})");
    const uint32_t id = r.sink.hvac[0].cmd_id;
    r.b.on_hvac_result({id, c.result, c.reason});
    r.settle();
    TEST_ASSERT_EQUAL_MESSAGE(1, r.count("hvac/result"), c.err ? c.err : "ok");
    TEST_ASSERT_EQUAL_STRING(result_json(id, c.ok, c.err).c_str(),
                             r.last("hvac/result")->payload.c_str());
  }
}

void test_only_mqtt_origin_results_are_published_and_only_once() {
  Rig r;
  r.connect();
  r.b.on_hvac_result({17, CmdResult::Applied, CmdReason::None});  // REST id
  r.b.on_hvac_result({0, CmdResult::Applied, CmdReason::None});
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));

  r.msg("hvac/set", R"({"fan":"1"})");
  const uint32_t id = r.sink.hvac[0].cmd_id;
  r.b.on_hvac_result({id, CmdResult::Applied, CmdReason::None});
  r.b.on_hvac_result({id, CmdResult::Applied, CmdReason::None});  // duplicate
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("hvac/result"));
}

void test_rest_ids_cannot_collide_with_mqtt_ids() {
  Rig r;
  r.connect();
  r.msg("hvac/set", R"({"fan":"1"})");
  // A REST command with a small id finishing must not look like ours.
  const uint32_t mine = r.sink.hvac[0].cmd_id;
  for (uint32_t rest_id : {1u, 2u, 100u, mine - 1}) {
    r.b.on_hvac_result({rest_id, CmdResult::Applied, CmdReason::None});
  }
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));
}

void test_results_while_disconnected_are_dropped() {
  Rig r;
  r.connect();
  r.msg("hvac/set", R"({"fan":"1"})");
  const uint32_t id = r.sink.hvac[0].cmd_id;
  r.b.on_link(false);
  r.b.on_hvac_result({id, CmdResult::Failed, CmdReason::Link});
  r.b.on_link(true);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));
}

void test_queued_results_are_discarded_on_disconnect() {
  Rig r;
  r.connect();
  r.msg("hvac/set", "{");
  r.b.on_link(false);
  r.b.on_link(true);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));
}

void test_result_queue_is_bounded_and_keeps_the_newest_in_order() {
  Rig r;
  r.connect();
  for (int i = 0; i < 20; ++i) r.msg("hvac/set", "{");
  r.settle();
  size_t n = 0;
  uint32_t prev = 0;
  for (const auto& m : r.tx.published) {
    if (m.topic != r.topic("hvac/result")) continue;
    json::Document d;
    TEST_ASSERT_TRUE(d.parse(m.payload).ok());
    const uint32_t id = static_cast<uint32_t>(*d.root().get("id").as_int64());
    TEST_ASSERT_TRUE(id > prev);
    prev = id;
    ++n;
  }
  TEST_ASSERT_EQUAL(8, n);
  TEST_ASSERT_EQUAL(kMqttCmdIdBase + 19, prev);
  TEST_ASSERT_EQUAL(12, r.b.stats().results_dropped);
}

void test_pending_id_table_overflow_is_harmless() {
  Rig r;
  r.connect();
  for (int i = 0; i < 40; ++i) r.msg("hvac/set", R"({"fan":"2"})");
  TEST_ASSERT_EQUAL(40, r.sink.hvac.size());
  // The newest commands are still tracked.
  const uint32_t newest = r.sink.hvac.back().cmd_id;
  r.b.on_hvac_result({newest, CmdResult::Applied, CmdReason::None});
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("hvac/result"));
}

void test_remote_temp_forms() {
  Rig r;
  r.connect();
  r.msg("hvac/remote_temp", "21.5");
  r.msg("hvac/remote_temp", R"({"temp":19})");
  r.msg("hvac/remote_temp", "null");
  r.msg("hvac/remote_temp", "");
  TEST_ASSERT_EQUAL(4, r.sink.remote.size());
  TEST_ASSERT_EQUAL(CmdOrigin::Mqtt, r.sink.remote[0].origin);
  TEST_ASSERT_FALSE(r.sink.remote[0].clear);
  TEST_ASSERT_EQUAL_FLOAT(21.5f, r.sink.remote[0].value_c);
  TEST_ASSERT_FALSE(r.sink.remote[1].clear);
  TEST_ASSERT_EQUAL_FLOAT(19.0f, r.sink.remote[1].value_c);
  TEST_ASSERT_TRUE(r.sink.remote[2].clear);
  TEST_ASSERT_TRUE(r.sink.remote[3].clear);
  TEST_ASSERT_EQUAL(4, r.b.stats().remote_temp_accepted);
}

void test_remote_temp_garbage_is_rejected_without_a_result() {
  Rig r;
  r.connect();
  for (const char* p : {"\"21\"", "true", "{}", "abc", "NaN", "1e999", "[1]",
                        "{\"temp\":\"x\"}", "21.5 22"}) {
    r.msg("hvac/remote_temp", p);
  }
  TEST_ASSERT_EQUAL(0, r.sink.remote.size());
  TEST_ASSERT_EQUAL(9, r.b.stats().remote_temp_rejected);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));
}

void test_remote_temp_out_of_range_publishes_a_range_result() {
  Rig r;
  r.connect();
  const char* bad[] = {"9.9", "41.1", "-127", R"({"temp":1000})"};
  uint32_t last_id = 0;
  for (const char* p : bad) {
    r.tx.clear();
    r.msg("hvac/remote_temp", p);
    r.settle();
    TEST_ASSERT_EQUAL_MESSAGE(1, r.count("hvac/result"), p);
    const auto* m = r.last("hvac/result");
    TEST_ASSERT_FALSE(m->retain);
    Doc d;
    TEST_ASSERT_TRUE(parse_into(d, m->payload));
    const auto id = static_cast<uint32_t>(
        d.root().get("id").as_double().value_or(0));
    TEST_ASSERT_TRUE(id >= kMqttCmdIdBase);
    TEST_ASSERT_TRUE(id > last_id);
    last_id = id;
    const std::string want = "{\"id\":" + std::to_string(id) +
                             ",\"ok\":false,\"error\":\"range\"}";
    TEST_ASSERT_EQUAL_STRING(want.c_str(), m->payload.c_str());
  }
  TEST_ASSERT_EQUAL(0, r.sink.remote.size());
  TEST_ASSERT_EQUAL(4, r.b.stats().remote_temp_rejected);
  TEST_ASSERT_EQUAL(0, r.b.stats().remote_temp_accepted);
}

void test_remote_temp_boundaries_and_recovery_after_a_rejection() {
  Rig r;
  r.connect();
  r.msg("hvac/remote_temp", "1000");
  r.msg("hvac/remote_temp", "10");
  r.msg("hvac/remote_temp", "-127");
  r.msg("hvac/remote_temp", "41");
  r.settle();
  TEST_ASSERT_EQUAL(2, r.sink.remote.size());
  TEST_ASSERT_EQUAL_FLOAT(10.0f, r.sink.remote[0].value_c);
  TEST_ASSERT_EQUAL_FLOAT(41.0f, r.sink.remote[1].value_c);
  // Only the rejections are answered.
  TEST_ASSERT_EQUAL(2, r.count("hvac/result"));
}

void test_remote_temp_range_rejection_shares_the_command_ids() {
  Rig r;
  r.connect();
  r.msg("hvac/set", R"({"fan":"2"})");
  r.msg("hvac/remote_temp", "21");  // accepted: consumes no id
  r.msg("hvac/remote_temp", "1000");
  r.msg("hvac/set", R"({"fan":"3"})");
  TEST_ASSERT_EQUAL(2, r.sink.hvac.size());
  TEST_ASSERT_EQUAL(r.sink.hvac[0].cmd_id + 2, r.sink.hvac[1].cmd_id);
}

void test_retained_out_of_range_remote_temp_is_not_answered() {
  Rig r;
  r.connect();
  r.msg("hvac/remote_temp", "1000", true);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));
  TEST_ASSERT_EQUAL(0, r.b.stats().remote_temp_rejected);
}

void test_sys_set_reboot_only_for_literal_true() {
  Rig r;
  r.connect();
  r.msg("sys/set", R"({"reboot":false})");
  r.msg("sys/set", R"({"reboot":1})");
  r.msg("sys/set", R"({"reboot":"true"})");
  r.msg("sys/set", R"({"reboot":null})");
  r.msg("sys/set", "reboot");
  r.msg("sys/set", "true");
  r.msg("sys/set", "");
  TEST_ASSERT_EQUAL(0, r.sink.reboots);
  r.msg("sys/set", R"({"reboot":true})");
  TEST_ASSERT_EQUAL(1, r.sink.reboots);
  TEST_ASSERT_EQUAL(2, r.b.stats().sys_set_accepted);  // false is valid
  TEST_ASSERT_EQUAL(6, r.b.stats().sys_set_rejected);
}

void test_sys_set_debug_toggles_reach_the_sink_and_the_mirror() {
  Rig r;
  r.connect();
  r.msg("sys/set", R"({"debug":{"mqtt_log":true,"packets":false}})");
  TEST_ASSERT_EQUAL(1, r.sink.debug.size());
  TEST_ASSERT_TRUE(*r.sink.debug[0].mqtt_log);
  TEST_ASSERT_FALSE(*r.sink.debug[0].packets);
  TEST_ASSERT_TRUE(r.b.debug_mqtt_log());
  TEST_ASSERT_FALSE(r.b.debug_trace());
  r.msg("sys/set", R"({"debug":{"packets":true}})");
  TEST_ASSERT_FALSE(r.sink.debug[1].mqtt_log.has_value());
  TEST_ASSERT_TRUE(r.b.debug_mqtt_log());  // unchanged
  TEST_ASSERT_TRUE(r.b.debug_trace());
  TEST_ASSERT_EQUAL(0, r.sink.reboots);
}

void test_sys_set_with_a_bad_part_does_nothing_at_all() {
  Rig r;
  r.connect();
  r.msg("sys/set", R"({"reboot":true,"debug":{"packets":"yes"}})");
  r.msg("sys/set", R"({"reboot":true,"debug":1})");
  TEST_ASSERT_EQUAL(0, r.sink.reboots);
  TEST_ASSERT_EQUAL(0, r.sink.debug.size());
  TEST_ASSERT_FALSE(r.b.debug_trace());
}

void test_sys_set_combines_debug_and_reboot() {
  Rig r;
  r.connect();
  r.msg("sys/set", R"({"debug":{"mqtt_log":true},"reboot":true})");
  TEST_ASSERT_EQUAL(1, r.sink.reboots);
  TEST_ASSERT_EQUAL(1, r.sink.debug.size());
}

void test_other_topics_are_ignored() {
  Rig r;
  r.connect();
  const char* topics[] = {"e4m/hvac-a1b2c3/hvac/set/",
                          "e4m/hvac-a1b2c3/HVAC/SET",
                          "e4m/hvac-a1b2c3/hvac/state",
                          "e4m/hvac-a1b2c3/sys/state",
                          "e4m/hvac-a1b2c3/hvac",
                          "e4m/other/hvac/set",
                          "hvac/set",
                          ""};
  for (const char* t : topics) {
    r.b.on_message(t, R"({"power":"on"})", false);
    r.b.on_message(t, R"({"reboot":true})", false);
  }
  TEST_ASSERT_EQUAL(0, r.sink.hvac.size());
  TEST_ASSERT_EQUAL(0, r.sink.reboots);
  TEST_ASSERT_EQUAL(16, r.b.stats().unknown_topic);
}

void test_unconfigured_or_invalid_bridge_ignores_everything() {
  fakes::MqttFakeTransport tx;
  fakes::MqttFakeSink sink;
  fakes::MqttFakeSysInfo sys;
  Bridge b(tx, sink, sink, sys);
  b.on_message("e4m/x/hvac/set", R"({"power":"on"})", false);
  b.on_message("e4m/x/sys/set", R"({"reboot":true})", false);
  b.on_link(true);
  b.tick(1);
  TEST_ASSERT_FALSE(b.valid());
  TEST_ASSERT_EQUAL(0, sink.hvac.size());
  TEST_ASSERT_EQUAL(0, sink.reboots);
  TEST_ASSERT_TRUE(tx.published.empty());
  TEST_ASSERT_TRUE(tx.subscribed.empty());
}

void test_messages_arriving_while_disconnected_are_dropped() {
  Rig r;
  r.msg("hvac/set", R"({"power":"on"})");  // never connected
  r.connect();
  r.b.on_link(false);
  r.msg("hvac/set", R"({"power":"on"})");
  r.msg("sys/set", R"({"reboot":true})");
  r.msg("hvac/remote_temp", "20");
  TEST_ASSERT_EQUAL(0, r.sink.hvac.size());
  TEST_ASSERT_EQUAL(0, r.sink.reboots);
  TEST_ASSERT_EQUAL(0, r.sink.remote.size());
}

void test_reject_is_logged_to_debug_log_only_when_enabled() {
  Rig r;
  r.connect();
  r.msg("hvac/set", "{");
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("debug/log"));
  r.msg("sys/set", R"({"debug":{"mqtt_log":true}})");
  r.msg("hvac/set", R"({"fan":"9"})");
  r.settle();
  TEST_ASSERT_EQUAL(1, r.count("debug/log"));
  const auto* m = r.last("debug/log");
  TEST_ASSERT_FALSE(m->retain);
  TEST_ASSERT_EQUAL(0, m->qos);
  // The payload is never echoed back into the log.
  TEST_ASSERT_TRUE(m->payload.find("fan") == std::string::npos);
}

}  // namespace

void run_incoming_tests() {
  RUN_TEST(test_valid_hvac_set_reaches_the_sink_with_mqtt_origin);
  RUN_TEST(test_command_ids_increase_and_are_unique);
  RUN_TEST(test_retained_commands_are_ignored_entirely);
  RUN_TEST(test_retained_reboot_never_reboots_across_reconnects);
  RUN_TEST(test_oversize_payload_is_dropped_and_counted);
  RUN_TEST(test_oversize_notices_are_rate_limited_and_lossless);
  RUN_TEST(test_only_oversize_drops_make_a_notice);
  RUN_TEST(test_invalid_message_is_answered_with_its_id);
  RUN_TEST(test_whole_message_is_rejected_when_one_value_is_bad);
  RUN_TEST(test_hvac_results_map_to_the_documented_errors);
  RUN_TEST(test_only_mqtt_origin_results_are_published_and_only_once);
  RUN_TEST(test_rest_ids_cannot_collide_with_mqtt_ids);
  RUN_TEST(test_results_while_disconnected_are_dropped);
  RUN_TEST(test_queued_results_are_discarded_on_disconnect);
  RUN_TEST(test_result_queue_is_bounded_and_keeps_the_newest_in_order);
  RUN_TEST(test_pending_id_table_overflow_is_harmless);
  RUN_TEST(test_remote_temp_forms);
  RUN_TEST(test_remote_temp_garbage_is_rejected_without_a_result);
  RUN_TEST(test_remote_temp_out_of_range_publishes_a_range_result);
  RUN_TEST(test_remote_temp_boundaries_and_recovery_after_a_rejection);
  RUN_TEST(test_remote_temp_range_rejection_shares_the_command_ids);
  RUN_TEST(test_retained_out_of_range_remote_temp_is_not_answered);
  RUN_TEST(test_sys_set_reboot_only_for_literal_true);
  RUN_TEST(test_sys_set_debug_toggles_reach_the_sink_and_the_mirror);
  RUN_TEST(test_sys_set_with_a_bad_part_does_nothing_at_all);
  RUN_TEST(test_sys_set_combines_debug_and_reboot);
  RUN_TEST(test_other_topics_are_ignored);
  RUN_TEST(test_unconfigured_or_invalid_bridge_ignores_everything);
  RUN_TEST(test_messages_arriving_while_disconnected_are_dropped);
  RUN_TEST(test_reject_is_logged_to_debug_log_only_when_enabled);
}
