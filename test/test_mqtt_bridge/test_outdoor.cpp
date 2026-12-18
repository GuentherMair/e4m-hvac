#include <unity.h>

#include <string>

#include "e4m/product_events.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "mqtt_rig.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using namespace e4m::mqtt_test;

namespace {

constexpr const char* kOutTopic = "zigbee2mqtt/Garten Sensor";

struct OutRig : Rig {
  OutRig() {
    cfg.out_topic = kOutTopic;
    cfg.out_path = ".temperature";
    TEST_ASSERT_EQUAL(ConfigStatus::Ok, b.configure(cfg));
  }
  void out(std::string_view payload, bool retained = false) {
    b.on_message(kOutTopic, payload, retained);
  }
};

void test_no_outdoor_topic_means_three_subscriptions() {
  Rig r;
  r.connect(true);
  TEST_ASSERT_EQUAL(3, r.tx.subscribed.size());
}

void test_the_outdoor_topic_is_subscribed_last_at_qos1() {
  OutRig r;
  r.connect(true);
  TEST_ASSERT_EQUAL(4, r.tx.subscribed.size());
  TEST_ASSERT_EQUAL_STRING(r.topic("sys/set").c_str(),
                           r.tx.subscribed[2].topic.c_str());
  TEST_ASSERT_EQUAL_STRING(kOutTopic, r.tx.subscribed[3].topic.c_str());
  TEST_ASSERT_EQUAL(1, r.tx.subscribed[3].qos);
}

void test_every_connect_subscribes_again() {
  OutRig r;
  for (int i = 0; i < 2; ++i) {
    r.b.on_link(true);
    r.settle();
    r.b.on_link(false);
  }
  TEST_ASSERT_EQUAL(8, r.tx.subscribed.size());
}

void test_a_refused_outdoor_subscribe_is_retried() {
  OutRig r;
  r.tx.fail_subscribe = true;
  r.b.on_link(true);
  r.settle(5);
  r.tx.fail_subscribe = false;
  r.advance_s(120);
  r.settle();
  TEST_ASSERT_EQUAL(4, r.tx.subscribed.size());
  TEST_ASSERT_EQUAL_STRING(kOutTopic, r.tx.subscribed[3].topic.c_str());
}

void test_a_temperature_reaches_the_sink() {
  OutRig r;
  r.connect();
  r.out(R"({"temperature":-3.5,"humidity":80})");
  TEST_ASSERT_EQUAL(1, r.sink.outdoor.size());
  TEST_ASSERT_EQUAL(OutdoorSource::Mqtt, r.sink.outdoor[0].source);
  TEST_ASSERT_EQUAL_FLOAT(-3.5f, r.sink.outdoor[0].value_c);
  TEST_ASSERT_EQUAL(1, r.b.stats().outdoor_accepted);
  TEST_ASSERT_EQUAL(0, r.sink.remote.size());
  TEST_ASSERT_EQUAL(0, r.sink.hvac.size());
}

void test_the_path_and_the_unit_come_from_the_config() {
  OutRig r;
  r.cfg.out_path = ".main.temp";
  r.cfg.out_fahrenheit = true;
  r.b.configure(r.cfg);
  r.connect();
  r.out(R"({"main":{"temp":23}})");
  TEST_ASSERT_EQUAL(1, r.sink.outdoor.size());
  TEST_ASSERT_EQUAL_FLOAT(-5.0f, r.sink.outdoor[0].value_c);
  r.cfg.out_path = "";  // bare number
  r.cfg.out_fahrenheit = false;
  r.b.configure(r.cfg);
  r.out("12.25");
  TEST_ASSERT_EQUAL(2, r.sink.outdoor.size());
  TEST_ASSERT_EQUAL_FLOAT(12.25f, r.sink.outdoor[1].value_c);
}

void test_bad_payloads_are_counted_and_not_delivered() {
  OutRig r;
  r.connect();
  r.out("not json");
  r.out(R"({"temperature":"cold"})");
  r.out(R"({"temp":5})");
  r.out(R"({"temperature":500})");
  r.out(R"({"temperature":null})");
  r.out("");
  r.out("12");  // a bare number does not match ".temperature"
  TEST_ASSERT_EQUAL(0, r.sink.outdoor.size());
  TEST_ASSERT_EQUAL(7, r.b.stats().outdoor_rejected);
  TEST_ASSERT_EQUAL(0, r.b.stats().outdoor_accepted);
  r.settle();
  TEST_ASSERT_EQUAL(0, r.count("hvac/result"));  // never answered
}

void test_retained_values_are_never_used() {
  OutRig r;
  r.connect();
  r.out(R"({"temperature":-3.5})", true);
  TEST_ASSERT_EQUAL(0, r.sink.outdoor.size());
  TEST_ASSERT_EQUAL(1, r.b.stats().retained_ignored);
  TEST_ASSERT_EQUAL(0, r.b.stats().outdoor_rejected);
}

void test_an_oversize_payload_is_dropped() {
  OutRig r;
  r.connect();
  std::string ok = R"({"temperature":4})";
  ok.resize(512, ' ');
  r.out(ok);
  TEST_ASSERT_EQUAL(1, r.sink.outdoor.size());
  r.out(ok + " ");
  TEST_ASSERT_EQUAL(1, r.sink.outdoor.size());
  TEST_ASSERT_EQUAL(1, r.b.stats().oversize_dropped);
}

void test_the_topic_is_unknown_when_it_is_not_configured() {
  Rig r;
  r.connect();
  r.b.on_message(kOutTopic, R"({"temperature":4})", false);
  TEST_ASSERT_EQUAL(0, r.sink.outdoor.size());
  TEST_ASSERT_EQUAL(1, r.b.stats().unknown_topic);
}

void test_nothing_is_taken_while_offline_or_rebooting() {
  OutRig r;
  r.out(R"({"temperature":4})");  // not connected yet
  r.connect();
  r.b.on_rebooting();
  r.out(R"({"temperature":4})");
  TEST_ASSERT_EQUAL(0, r.sink.outdoor.size());
}

void test_a_new_topic_while_connected_requires_a_reconnect() {
  OutRig r;
  r.connect();
  r.cfg.out_topic = "other/outside";
  TEST_ASSERT_EQUAL(ConfigStatus::Ok, r.b.configure(r.cfg));
  TEST_ASSERT_TRUE(r.b.reconnect_required());
  r.b.on_link(false);
  r.connect(true);
  TEST_ASSERT_EQUAL(4, r.tx.subscribed.size());
  TEST_ASSERT_EQUAL_STRING("other/outside", r.tx.subscribed[3].topic.c_str());
  r.b.on_message(kOutTopic, R"({"temperature":4})", false);
  TEST_ASSERT_EQUAL(0, r.sink.outdoor.size());  // the old topic is unknown
  r.b.on_message("other/outside", R"({"temperature":4})", false);
  TEST_ASSERT_EQUAL(1, r.sink.outdoor.size());
}

void test_a_first_topic_while_connected_requires_a_reconnect() {
  Rig r;
  r.connect();
  r.cfg.out_topic = kOutTopic;
  r.b.configure(r.cfg);
  TEST_ASSERT_TRUE(r.b.reconnect_required());
}

void test_other_changes_keep_the_connection() {
  OutRig r;
  r.connect();
  r.cfg.out_path = ".t";
  r.cfg.out_fahrenheit = true;
  r.b.configure(r.cfg);
  TEST_ASSERT_FALSE(r.b.reconnect_required());
  r.cfg.out_topic = "";  // switched to another source
  r.b.configure(r.cfg);
  TEST_ASSERT_FALSE(r.b.reconnect_required());
  r.out(R"({"t":50})");
  TEST_ASSERT_EQUAL(0, r.sink.outdoor.size());
  TEST_ASSERT_EQUAL(1, r.b.stats().unknown_topic);
}

void test_a_topic_inside_the_base_topic_is_refused() {
  const std::string inside[] = {
      std::string(kBase), std::string(kBase) + "/hvac/set",
      std::string(kBase) + "/env/state", std::string(kBase) + "/x"};
  for (const std::string& t : inside) {
    Rig r;
    r.cfg.out_topic = t;
    TEST_ASSERT_EQUAL(ConfigStatus::BadForeignTopic, r.b.configure(r.cfg));
    TEST_ASSERT_TRUE(r.b.valid());
    r.connect(true);
    TEST_ASSERT_EQUAL(3, r.tx.subscribed.size());
    r.b.on_message(t, R"({"temperature":4})", false);
    TEST_ASSERT_EQUAL(0, r.sink.outdoor.size());
  }
  // A neighbour that merely shares the prefix is fine.
  const std::string neighbour = std::string(kBase) + "x/temp";
  Rig r;
  r.cfg.out_topic = neighbour;
  TEST_ASSERT_EQUAL(ConfigStatus::Ok, r.b.configure(r.cfg));
}

void test_malformed_topics_are_refused() {
  const std::string bad[] = {"a/+/b", "a/#", "#", "$SYS/x", "a\tb", "a//b",
                             "a/", std::string(65, 'a')};
  for (const std::string& t : bad) {
    Rig r;
    r.cfg.out_topic = t;
    TEST_ASSERT_EQUAL_MESSAGE(ConfigStatus::BadForeignTopic,
                              r.b.configure(r.cfg), t.c_str());
    r.connect(true);
    TEST_ASSERT_EQUAL(3, r.tx.subscribed.size());
  }
  for (const char* ok : {"/leading", "home/außen/t", "Garten Sensor", "a"}) {
    Rig r;
    r.cfg.out_topic = ok;
    TEST_ASSERT_EQUAL_MESSAGE(ConfigStatus::Ok, r.b.configure(r.cfg), ok);
  }
  const std::string longest(64, 'a');
  Rig r;
  r.cfg.out_topic = longest;
  TEST_ASSERT_EQUAL(ConfigStatus::Ok, r.b.configure(r.cfg));
}

void test_a_refused_topic_is_dropped_not_kept() {
  OutRig r;
  r.cfg.out_topic = "a/+";
  TEST_ASSERT_EQUAL(ConfigStatus::BadForeignTopic, r.b.configure(r.cfg));
  r.connect(true);
  TEST_ASSERT_EQUAL(3, r.tx.subscribed.size());  // not the previous one
}

void test_an_overlong_path_means_no_value_is_taken() {
  const std::string too_long(33, 'a');
  OutRig r;
  r.cfg.out_path = too_long;
  TEST_ASSERT_EQUAL(ConfigStatus::BadForeignPath, r.b.configure(r.cfg));
  r.connect();
  r.out(R"({"temperature":4})");
  TEST_ASSERT_EQUAL(0, r.sink.outdoor.size());
}

void test_the_discovery_and_state_output_do_not_change() {
  Rig plain;
  plain.connect(true);
  OutRig out;
  out.connect(true);
  TEST_ASSERT_EQUAL(plain.tx.published.size(), out.tx.published.size());
  for (size_t i = 0; i < plain.tx.published.size(); ++i) {
    TEST_ASSERT_EQUAL_STRING(plain.tx.published[i].topic.c_str(),
                             out.tx.published[i].topic.c_str());
  }
}

}  // namespace

void run_outdoor_tests() {
  RUN_TEST(test_no_outdoor_topic_means_three_subscriptions);
  RUN_TEST(test_the_outdoor_topic_is_subscribed_last_at_qos1);
  RUN_TEST(test_every_connect_subscribes_again);
  RUN_TEST(test_a_refused_outdoor_subscribe_is_retried);
  RUN_TEST(test_a_temperature_reaches_the_sink);
  RUN_TEST(test_the_path_and_the_unit_come_from_the_config);
  RUN_TEST(test_bad_payloads_are_counted_and_not_delivered);
  RUN_TEST(test_retained_values_are_never_used);
  RUN_TEST(test_an_oversize_payload_is_dropped);
  RUN_TEST(test_the_topic_is_unknown_when_it_is_not_configured);
  RUN_TEST(test_nothing_is_taken_while_offline_or_rebooting);
  RUN_TEST(test_a_new_topic_while_connected_requires_a_reconnect);
  RUN_TEST(test_a_first_topic_while_connected_requires_a_reconnect);
  RUN_TEST(test_other_changes_keep_the_connection);
  RUN_TEST(test_a_topic_inside_the_base_topic_is_refused);
  RUN_TEST(test_malformed_topics_are_refused);
  RUN_TEST(test_a_refused_topic_is_dropped_not_kept);
  RUN_TEST(test_an_overlong_path_means_no_value_is_taken);
  RUN_TEST(test_the_discovery_and_state_output_do_not_change);
}
