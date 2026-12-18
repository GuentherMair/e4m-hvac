#include <unity.h>

#include <cstring>
#include <string>

#include "e4m/product_events.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "e4m/tokens.hpp"
#include "mqtt_rig.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using namespace e4m::mqtt_test;

namespace {

const char* kCool22 =
    R"({"link":true,"power":"on","mode":"cool","setpoint":22.0,"fan":"auto",)"
    R"("vane":"auto","wide_vane":"c","isee":false,"room_temp":23.5,)"
    R"("operating":true,"compressor_hz":30,"remote_active":false})";

// Connected rig with a unit that reported cool/22 and is running.
void bring_up(Rig& r) {
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.b.on_hvac_status(status(23.5f, true, 30));
  r.connect();
}

size_t states(const Rig& r) { return r.count("hvac/state"); }

std::string state(const Rig& r) {
  const auto* m = r.last("hvac/state");
  return m ? m->payload : std::string("<none>");
}

void test_initial_state_before_any_unit_report_is_just_the_link() {
  Rig r;
  r.connect(true);
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_EQUAL_STRING(R"({"link":false})", state(r).c_str());
  const auto* m = r.last("hvac/state");
  TEST_ASSERT_TRUE(m->retain);
  TEST_ASSERT_EQUAL(0, m->qos);
}

void test_state_is_published_on_connect_with_known_values() {
  Rig r;
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.b.on_hvac_status(status(23.5f, true, 30));
  r.connect(true);
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_EQUAL_STRING(kCool22, state(r).c_str());
}

void test_setting_changes_publish_immediately() {
  Rig r;
  bring_up(r);
  HvacSettings s = cool_settings();
  s.setpoint_c = 23.0f;
  r.b.on_hvac_settings(s);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"setpoint\":23.0"));

  s.fan = Fan::L2;
  r.b.on_hvac_settings(s);
  r.settle();
  TEST_ASSERT_EQUAL(2, states(r));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"fan\":\"2\""));

  s.mode = Mode::Heat;
  s.power = Power::Off;
  s.vane = Vane::Swing;
  s.wide_vane = WideVane::Split;
  s.isee = true;
  r.b.on_hvac_settings(s);
  r.settle();
  TEST_ASSERT_EQUAL(3, states(r));
  TEST_ASSERT_EQUAL_STRING(
      R"({"link":true,"power":"off","mode":"heat","setpoint":23.0,"fan":"2",)"
      R"("vane":"swing","wide_vane":"split","isee":true,"room_temp":23.5,)"
      R"("operating":true,"compressor_hz":30,"remote_active":false})",
      state(r).c_str());
}

void test_each_setting_field_triggers_a_publish() {
  const auto mutate = {
      +[](HvacSettings& s) { s.power = Power::Off; },
      +[](HvacSettings& s) { s.mode = Mode::Dry; },
      +[](HvacSettings& s) { s.setpoint_c = 22.5f; },
      +[](HvacSettings& s) { s.fan = Fan::Quiet; },
      +[](HvacSettings& s) { s.vane = Vane::P3; },
      +[](HvacSettings& s) { s.wide_vane = WideVane::LL; },
      +[](HvacSettings& s) { s.isee = true; },
  };
  for (auto fn : mutate) {
    Rig r;
    bring_up(r);
    HvacSettings s = cool_settings();
    fn(s);
    r.b.on_hvac_settings(s);
    r.settle();
    TEST_ASSERT_EQUAL(1, states(r));
  }
}

void test_identical_reports_do_not_republish() {
  Rig r;
  bring_up(r);
  for (int i = 0; i < 5; ++i) {
    r.b.on_hvac_settings(cool_settings());
    r.b.on_hvac_status(status(23.5f, true, 30));
    r.b.on_hvac_link(true);
    r.advance_s(1);
    r.settle();
  }
  TEST_ASSERT_EQUAL(0, states(r));
}

void test_room_temp_and_compressor_changes_are_coalesced_to_30_s() {
  Rig r;
  bring_up(r);  // published at t = 0
  r.advance_s(1);
  r.b.on_hvac_status(status(23.0f, true, 30));
  r.settle();
  TEST_ASSERT_EQUAL(0, states(r));
  r.advance_s(5);
  r.b.on_hvac_status(status(22.5f, true, 41));
  r.settle();
  TEST_ASSERT_EQUAL(0, states(r));
  r.advance_s(23);  // t = 29
  r.settle();
  TEST_ASSERT_EQUAL(0, states(r));
  r.clock.advance_us(999999);  // t = 29.999999
  r.settle();
  TEST_ASSERT_EQUAL(0, states(r));
  r.clock.advance_us(1);  // t = 30
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  // One publish with the LATEST values.
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"room_temp\":22.5"));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"compressor_hz\":41"));
  // Nothing more pending.
  r.advance_s(29);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
}

void test_a_burst_of_status_changes_gives_one_publish() {
  Rig r;
  bring_up(r);
  for (int i = 0; i < 100; ++i) {
    r.b.on_hvac_status(status(20.0f + 0.5f * (i % 7), true,
                              static_cast<uint8_t>(i)));
    r.advance(100000);
    r.settle();
  }
  TEST_ASSERT_EQUAL(0, states(r));
  r.advance_s(30);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
}

void test_operating_and_remote_active_publish_immediately_inside_the_window() {
  Rig r;
  bring_up(r);
  r.advance_s(2);
  r.b.on_hvac_status(status(23.5f, false, 0));
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"operating\":false"));
  r.advance_s(2);
  r.b.on_hvac_status(status(23.5f, false, 0, true));
  r.settle();
  TEST_ASSERT_EQUAL(2, states(r));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"remote_active\":true"));
}

void test_an_immediate_publish_carries_pending_slow_values() {
  Rig r;
  bring_up(r);
  r.advance_s(2);
  r.b.on_hvac_status(status(21.0f, true, 55));  // slow only
  r.settle();
  TEST_ASSERT_EQUAL(0, states(r));
  r.advance_s(1);
  HvacSettings s = cool_settings();
  s.setpoint_c = 20.0f;
  r.b.on_hvac_settings(s);  // immediate
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"room_temp\":21.0"));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"compressor_hz\":55"));
  // The slow change was delivered, so it does not fire again at t = 30.
  r.advance_s(30);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
}

void test_heartbeat_every_60_s() {
  Rig r;
  bring_up(r);
  r.advance_s(59);
  r.clock.advance_us(999999);
  r.settle();
  TEST_ASSERT_EQUAL(0, states(r));
  r.clock.advance_us(1);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_EQUAL_STRING(kCool22, state(r).c_str());
  r.advance_s(60);
  r.settle();
  TEST_ASSERT_EQUAL(2, states(r));
  r.advance_s(59);
  r.settle();
  TEST_ASSERT_EQUAL(2, states(r));
}

void test_any_publish_restarts_the_heartbeat() {
  Rig r;
  bring_up(r);
  r.advance_s(40);
  HvacSettings s = cool_settings();
  s.mode = Mode::Dry;
  r.b.on_hvac_settings(s);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  r.advance_s(59);  // t = 99: 59 s after the change
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  r.advance_s(1);  // t = 100
  r.settle();
  TEST_ASSERT_EQUAL(2, states(r));
}

void test_link_loss_marks_the_state_stale() {
  Rig r;
  bring_up(r);
  r.advance_s(3);
  r.b.on_hvac_link(false);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_EQUAL_STRING(
      R"({"link":false,"power":"on","mode":"cool","setpoint":22.0,"fan":"auto",)"
      R"("vane":"auto","wide_vane":"c","isee":false,"room_temp":23.5,)"
      R"("operating":true,"compressor_hz":30,"remote_active":false,)"
      R"("stale":true})",
      state(r).c_str());
  // The stale document keeps being refreshed by the heartbeat.
  r.advance_s(60);
  r.settle();
  TEST_ASSERT_EQUAL(2, states(r));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"stale\":true"));
}

void test_link_recovery_clears_stale() {
  Rig r;
  bring_up(r);
  r.b.on_hvac_link(false);
  r.settle();
  r.advance_s(1);
  r.b.on_hvac_link(true);
  r.settle();
  TEST_ASSERT_EQUAL(2, states(r));
  TEST_ASSERT_EQUAL_STRING(kCool22, state(r).c_str());
}

void test_repeated_link_events_do_not_republish() {
  Rig r;
  bring_up(r);
  r.b.on_hvac_link(true);
  r.b.on_hvac_link(true);
  r.settle();
  TEST_ASSERT_EQUAL(0, states(r));
}

void test_changes_while_mqtt_is_down_are_published_on_reconnect() {
  Rig r;
  bring_up(r);
  r.b.on_link(false);
  HvacSettings s = cool_settings();
  s.setpoint_c = 19.0f;
  r.b.on_hvac_settings(s);
  r.b.on_hvac_status(status(25.0f, false, 0));
  r.advance_s(120);
  r.tick();
  TEST_ASSERT_EQUAL(0, states(r));
  TEST_ASSERT_EQUAL(UINT64_MAX, r.b.next_due_us());
  r.connect(true);
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"setpoint\":19.0"));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"room_temp\":25.0"));
}

void test_next_due_tracks_the_schedule() {
  Rig r;
  bring_up(r);  // published at t = 0
  TEST_ASSERT_EQUAL_UINT64(60 * kSec, r.b.next_due_us());  // heartbeat
  r.advance_s(5);
  r.b.on_hvac_status(status(22.0f, true, 30));  // slow
  TEST_ASSERT_EQUAL_UINT64(30 * kSec, r.b.next_due_us());
  HvacSettings s = cool_settings();
  s.fan = Fan::L1;
  r.b.on_hvac_settings(s);  // immediate
  TEST_ASSERT_EQUAL_UINT64(0, r.b.next_due_us());
  r.settle();
  // sys/state is next (t = 60); then the restarted hvac heartbeat (t = 65).
  TEST_ASSERT_EQUAL_UINT64(60 * kSec, r.b.next_due_us());
  r.advance_s(55);
  r.settle();
  TEST_ASSERT_EQUAL_UINT64(65 * kSec, r.b.next_due_us());
}

void test_failed_publish_is_retried_with_the_latest_value() {
  Rig r;
  bring_up(r);
  r.advance_s(2);
  HvacSettings s = cool_settings();
  s.setpoint_c = 24.0f;
  r.b.on_hvac_settings(s);
  r.tx.fail_all = true;
  r.tick();
  TEST_ASSERT_EQUAL(0, states(r));
  TEST_ASSERT_EQUAL(1, r.b.stats().publish_failures);
  // The retry is paced, not a busy loop.
  TEST_ASSERT_TRUE(r.b.next_due_us() > r.now());
  TEST_ASSERT_TRUE(r.b.next_due_us() <= r.now() + kRetryGapUs);
  // A newer value arrives while the transport is down.
  s.setpoint_c = 25.0f;
  r.b.on_hvac_settings(s);
  r.advance(kRetryGapUs);
  r.tx.fail_all = false;
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"setpoint\":25.0"));
  r.advance_s(1);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));  // not sent twice
}

void test_a_failed_publish_does_not_consume_the_throttle() {
  Rig r;
  bring_up(r);
  r.advance_s(5);
  r.b.on_hvac_status(status(20.0f, true, 30));
  r.advance_s(25);  // t = 30: the coalesced publish is due
  r.tx.fail_all = true;
  r.tick();
  TEST_ASSERT_EQUAL(0, states(r));
  r.advance(kRetryGapUs);  // t = 30.5
  r.tx.fail_all = false;
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));  // retried at once, not at t = 60
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"room_temp\":20.0"));
}

void test_a_failed_heartbeat_is_retried_not_skipped() {
  Rig r;
  bring_up(r);
  r.advance_s(60);
  r.tx.fail_all = true;
  r.tick();
  r.tick();
  r.tx.fail_all = false;
  r.advance(kRetryGapUs);
  r.settle();
  TEST_ASSERT_EQUAL(1, states(r));
}

void test_state_documents_stay_within_the_budget() {
  Rig r;
  bring_up(r);
  HvacSettings s = cool_settings();
  s.setpoint_c = -100.5f;
  r.b.on_hvac_settings(s);
  r.b.on_hvac_status(status(-100.5f, true, 255, true));
  r.b.on_hvac_link(false);
  r.settle();
  TEST_ASSERT_TRUE(r.last("hvac/state")->payload.size() <= 512);
  Doc d;
  TEST_ASSERT_TRUE(parse_into(d, r.last("hvac/state")->payload));
}

void test_nan_room_temperature_is_left_out_not_printed() {
  Rig r;
  r.b.on_hvac_link(true);
  r.b.on_hvac_settings(cool_settings());
  r.b.on_hvac_status(status(kNaN, false, 0));
  r.connect(true);
  TEST_ASSERT_NULL(strstr(state(r).c_str(), "room_temp"));
  TEST_ASSERT_NULL(strstr(state(r).c_str(), "nan"));
  TEST_ASSERT_NOT_NULL(strstr(state(r).c_str(), "\"operating\":false"));
}

// Every enum value goes out as its lower-case token in hvac/state and the
// same token is accepted back through hvac/set.
template <typename E, typename Set, typename Get>
void round_trip(Rig& r, E last, const char* key, Set set, Get get) {
  for (int i = 0; i <= static_cast<int>(last); ++i) {
    const E v = static_cast<E>(i);
    HvacSettings s = cool_settings();
    set(s, v);
    r.b.on_hvac_settings(s);
    r.settle();
    const std::string token(to_token(v));
    const std::string needle = std::string("\"") + key + "\":\"" + token + "\"";
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(state(r).c_str(), needle.c_str()),
                                 needle.c_str());
    r.sink.hvac.clear();
    r.msg("hvac/set", std::string("{\"") + key + "\":\"" + token + "\"}");
    TEST_ASSERT_EQUAL(1, r.sink.hvac.size());
    TEST_ASSERT_TRUE_MESSAGE(get(r.sink.hvac[0].patch) == v, needle.c_str());
  }
}

void test_every_token_goes_out_and_comes_back_in() {
  Rig r;
  bring_up(r);
  round_trip(r, Power::On, "power", [](HvacSettings& s, Power v) { s.power = v; },
             [](const SettingsPatch& p) { return *p.power; });
  round_trip(r, Mode::Heat, "mode", [](HvacSettings& s, Mode v) { s.mode = v; },
             [](const SettingsPatch& p) { return *p.mode; });
  round_trip(r, Fan::L4, "fan", [](HvacSettings& s, Fan v) { s.fan = v; },
             [](const SettingsPatch& p) { return *p.fan; });
  round_trip(r, Vane::Swing, "vane", [](HvacSettings& s, Vane v) { s.vane = v; },
             [](const SettingsPatch& p) { return *p.vane; });
  round_trip(r, WideVane::Swing, "wide_vane",
             [](HvacSettings& s, WideVane v) { s.wide_vane = v; },
             [](const SettingsPatch& p) { return *p.wide_vane; });
}

}  // namespace

void run_state_tests() {
  RUN_TEST(test_every_token_goes_out_and_comes_back_in);
  RUN_TEST(test_initial_state_before_any_unit_report_is_just_the_link);
  RUN_TEST(test_state_is_published_on_connect_with_known_values);
  RUN_TEST(test_setting_changes_publish_immediately);
  RUN_TEST(test_each_setting_field_triggers_a_publish);
  RUN_TEST(test_identical_reports_do_not_republish);
  RUN_TEST(test_room_temp_and_compressor_changes_are_coalesced_to_30_s);
  RUN_TEST(test_a_burst_of_status_changes_gives_one_publish);
  RUN_TEST(test_operating_and_remote_active_publish_immediately_inside_the_window);
  RUN_TEST(test_an_immediate_publish_carries_pending_slow_values);
  RUN_TEST(test_heartbeat_every_60_s);
  RUN_TEST(test_any_publish_restarts_the_heartbeat);
  RUN_TEST(test_link_loss_marks_the_state_stale);
  RUN_TEST(test_link_recovery_clears_stale);
  RUN_TEST(test_repeated_link_events_do_not_republish);
  RUN_TEST(test_changes_while_mqtt_is_down_are_published_on_reconnect);
  RUN_TEST(test_next_due_tracks_the_schedule);
  RUN_TEST(test_failed_publish_is_retried_with_the_latest_value);
  RUN_TEST(test_a_failed_publish_does_not_consume_the_throttle);
  RUN_TEST(test_a_failed_heartbeat_is_retried_not_skipped);
  RUN_TEST(test_state_documents_stay_within_the_budget);
  RUN_TEST(test_nan_room_temperature_is_left_out_not_printed);
}
