#include <unity.h>

#include <cstdint>
#include <string>
#include <vector>

#include "e4m/settings/rules.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/types.hpp"
#include "settings_fake_sink.hpp"
#include "settings_fake_store.hpp"

using namespace e4m::settings;
using e4m::ConfigGroup;
using e4m::fakes::FakeStore;
using e4m::fakes::RecordingSink;

namespace {

const DeviceContext kCtx{{0x24, 0x0A, 0xC4, 0x0A, 0xF1, 0xB2}};

int st(Status s) { return static_cast<int>(s); }
int st(LoadStatus s) { return static_cast<int>(s); }
int gi(ConfigGroup g) { return static_cast<int>(g); }

struct Rig {
  FakeStore store;
  RecordingSink sink;
  Settings settings{store, &sink, kCtx};
};

// Reads the facade from inside the callback, as a real owner might.
class ReadingSink final : public IChangeSink {
 public:
  void on_changed(ConfigGroup g) override {
    if (g == ConfigGroup::Net) seen_ssid = std::string(s->net().ssid.view());
    ++calls;
  }
  Settings* s = nullptr;
  std::string seen_ssid;
  int calls = 0;
};

}  // namespace

static void test_load_all_on_empty_store_reports_missing_and_uses_defaults() {
  Rig r;
  const Settings::LoadReport rep = r.settings.load_all();
  TEST_ASSERT_EQUAL_UINT(5, rep.groups.size());
  for (const auto& g : rep.groups) {
    TEST_ASSERT_EQUAL_INT(st(LoadStatus::Missing), st(g.status));
  }
  TEST_ASSERT_FALSE(rep.any_fault());
  TEST_ASSERT_EQUAL_STRING("hvac-0af1b2", r.settings.net().hostname.c_str());
  TEST_ASSERT_EQUAL_UINT16(1883, r.settings.mqtt().port);
  TEST_ASSERT_EQUAL_UINT8(16, r.settings.unit().min_c);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, r.settings.env().temp_offset_c);
  TEST_ASSERT_EQUAL_UINT8(0, r.settings.auth().len);
  TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());
}

static void test_update_routes_by_patch_type_and_notifies_once_each() {
  Rig r;
  r.settings.load_all();

  NetPatch n;
  n.ssid = "home";
  MqttPatch m;
  m.host = "broker.local";
  UnitPatch u;
  u.min_c = 18;
  EnvPatch e;
  e.altitude_m = 120;
  const uint8_t rec[] = {1, 2, 3, 4, 5, 6, 7, 8};
  AuthPatch a{rec, sizeof rec};

  TEST_ASSERT_TRUE(r.settings.update(n).ok());
  TEST_ASSERT_TRUE(r.settings.update(m).ok());
  TEST_ASSERT_TRUE(r.settings.update(u).ok());
  TEST_ASSERT_TRUE(r.settings.update(e).ok());
  TEST_ASSERT_TRUE(r.settings.update(a).ok());

  TEST_ASSERT_EQUAL_STRING("home", r.settings.net().ssid.c_str());
  TEST_ASSERT_EQUAL_STRING("broker.local", r.settings.mqtt().host.c_str());
  TEST_ASSERT_EQUAL_UINT8(18, r.settings.unit().min_c);
  TEST_ASSERT_EQUAL_INT16(120, r.settings.env().altitude_m);
  TEST_ASSERT_EQUAL_UINT8(8, r.settings.auth().len);

  TEST_ASSERT_EQUAL_UINT(5, r.sink.count());
  const ConfigGroup order[] = {ConfigGroup::Net, ConfigGroup::Mqtt,
                               ConfigGroup::Unit, ConfigGroup::Env,
                               ConfigGroup::Auth};
  // Fed in call order: net, mqtt, unit, env, auth.
  TEST_ASSERT_EQUAL_INT(gi(order[0]), gi(r.sink.calls[0]));
  TEST_ASSERT_EQUAL_INT(gi(order[1]), gi(r.sink.calls[1]));
  TEST_ASSERT_EQUAL_INT(gi(order[2]), gi(r.sink.calls[2]));
  TEST_ASSERT_EQUAL_INT(gi(order[3]), gi(r.sink.calls[3]));
  TEST_ASSERT_EQUAL_INT(gi(order[4]), gi(r.sink.calls[4]));
  TEST_ASSERT_TRUE(r.store.has("net") && r.store.has("mqtt") &&
                   r.store.has("unit") && r.store.has("env") &&
                   r.store.has("auth"));
}

static void test_failed_updates_never_notify() {
  Rig r;
  r.settings.load_all();
  NetPatch bad;
  bad.hostname = "-bad-";
  TEST_ASSERT_EQUAL_INT(st(Status::Invalid), st(r.settings.update(bad).status));
  r.store.fail_write_at(1);
  UnitPatch u;
  u.min_c = 20;
  TEST_ASSERT_EQUAL_INT(st(Status::StoreFailed),
                        st(r.settings.update(u).status));
  TEST_ASSERT_EQUAL_UINT(0, r.sink.count());
  TEST_ASSERT_EQUAL_UINT8(16, r.settings.unit().min_c);
}

static void test_one_group_failing_does_not_touch_the_others() {
  Rig r;
  r.settings.load_all();
  MqttPatch m;
  m.host = "broker.local";
  TEST_ASSERT_TRUE(r.settings.update(m).ok());
  r.store.fail_all_writes(true);
  NetPatch n;
  n.ssid = "x";
  TEST_ASSERT_FALSE(r.settings.update(n).ok());
  TEST_ASSERT_EQUAL_STRING("broker.local", r.settings.mqtt().host.c_str());
  TEST_ASSERT_TRUE(r.settings.net().ssid.empty());
}

static void test_state_is_committed_before_the_sink_runs() {
  FakeStore store;
  ReadingSink sink;
  Settings s(store, &sink, kCtx);
  sink.s = &s;
  s.load_all();
  NetPatch n;
  n.ssid = "fresh";
  TEST_ASSERT_TRUE(s.update(n).ok());
  TEST_ASSERT_EQUAL_INT(1, sink.calls);
  TEST_ASSERT_EQUAL_STRING("fresh", sink.seen_ssid.c_str());
}

static void test_set_sink_after_construction() {
  FakeStore store;
  Settings s(store, nullptr, kCtx);
  s.load_all();
  UnitPatch u;
  u.min_c = 20;
  TEST_ASSERT_TRUE(s.update(u).ok());  // no sink: fine
  RecordingSink sink;
  s.set_sink(&sink);
  u.min_c = 21;
  TEST_ASSERT_TRUE(s.update(u).ok());
  TEST_ASSERT_EQUAL_UINT(1, sink.count(ConfigGroup::Unit));
}

static void test_everything_survives_a_reboot() {
  FakeStore store;
  RecordingSink sink;
  {
    Settings s(store, &sink, kCtx);
    s.load_all();
    NetPatch n;
    n.hostname = "lounge";
    n.psk = "wifi-secret-1";
    n.ssid = "net";
    MqttPatch m;
    m.host = "10.0.0.2";
    m.password = "mq-secret";
    UnitPatch u;
    u.min_c = 19;
    u.max_c = 28;
    u.step = 0.5f;
    EnvPatch e;
    e.temp_offset_c = -1.5f;
    e.altitude_m = 800;
    const uint8_t rec[kAuthMax] = {9, 8, 7};
    TEST_ASSERT_TRUE(s.update(n).ok());
    TEST_ASSERT_TRUE(s.update(m).ok());
    TEST_ASSERT_TRUE(s.update(u).ok());
    TEST_ASSERT_TRUE(s.update(e).ok());
    TEST_ASSERT_TRUE(s.update(AuthPatch{rec, kAuthMax}).ok());
  }
  Settings s2(store, &sink, kCtx);
  const Settings::LoadReport rep = s2.load_all();
  for (const auto& g : rep.groups) {
    TEST_ASSERT_EQUAL_INT(st(LoadStatus::Ok), st(g.status));
  }
  TEST_ASSERT_EQUAL_STRING("lounge", s2.net().hostname.c_str());
  TEST_ASSERT_EQUAL_STRING("wifi-secret-1", s2.net().psk.c_str());
  TEST_ASSERT_EQUAL_STRING("mq-secret", s2.mqtt().password.c_str());
  TEST_ASSERT_EQUAL_UINT8(28, s2.unit().max_c);
  TEST_ASSERT_EQUAL_FLOAT(0.5f, limits_from(s2.unit()).step);
  TEST_ASSERT_EQUAL_FLOAT(-1.5f, s2.env().temp_offset_c);
  TEST_ASSERT_EQUAL_UINT8(kAuthMax, s2.auth().len);
  TEST_ASSERT_EQUAL_UINT8(9, s2.auth().data[0]);
}

static void test_corruption_is_isolated_to_its_group_and_reported() {
  Rig base;
  base.settings.load_all();
  NetPatch n;
  n.ssid = "home";
  MqttPatch m;
  m.host = "broker.local";
  TEST_ASSERT_TRUE(base.settings.update(n).ok());
  TEST_ASSERT_TRUE(base.settings.update(m).ok());

  Rig r;
  r.store.put_raw("net", base.store.raw("net"));
  r.store.put_raw("mqtt", base.store.raw("mqtt"));
  r.store.flip("net", 3);
  const Settings::LoadReport rep = r.settings.load_all();
  TEST_ASSERT_TRUE(rep.any_fault());
  size_t faults = 0;
  for (const auto& g : rep.groups) {
    if (is_fault(g.status)) {
      ++faults;
      TEST_ASSERT_EQUAL_INT(gi(ConfigGroup::Net), gi(g.group));
      TEST_ASSERT_EQUAL_INT(st(LoadStatus::BadCrc), st(g.status));
    }
  }
  TEST_ASSERT_EQUAL_UINT(1, faults);
  TEST_ASSERT_TRUE(r.settings.net().ssid.empty());
  TEST_ASSERT_EQUAL_STRING("hvac-0af1b2", r.settings.net().hostname.c_str());
  TEST_ASSERT_EQUAL_STRING("broker.local", r.settings.mqtt().host.c_str());
}

static void test_newer_group_is_read_only_others_stay_writable() {
  Rig base;
  base.settings.load_all();
  NetPatch n;
  n.ssid = "home";
  TEST_ASSERT_TRUE(base.settings.update(n).ok());
  std::vector<uint8_t> future = base.store.raw("net");
  future[0] = NetCodec::kVersion + 1;  // newer schema, re-sealed (CRC)
  seal_blob(future.data(), future.size() - 4, future.size());

  Rig r;
  r.store.put_raw("net", future);
  const Settings::LoadReport rep = r.settings.load_all();
  TEST_ASSERT_TRUE(rep.any_fault());
  TEST_ASSERT_TRUE(r.settings.read_only<NetCodec>());
  NetPatch again;
  again.ssid = "other";
  TEST_ASSERT_EQUAL_INT(st(Status::ReadOnly),
                        st(r.settings.update(again).status));
  TEST_ASSERT_TRUE(r.store.raw("net") == future);
  UnitPatch u;
  u.min_c = 20;
  TEST_ASSERT_TRUE(r.settings.update(u).ok());
}

static void test_factory_reset_erases_and_restores_defaults_silently() {
  Rig r;
  r.settings.load_all();
  NetPatch n;
  n.ssid = "home";
  n.psk = "wifi-secret-1";
  UnitPatch u;
  u.min_c = 20;
  TEST_ASSERT_TRUE(r.settings.update(n).ok());
  TEST_ASSERT_TRUE(r.settings.update(u).ok());
  const size_t notified = r.sink.count();

  TEST_ASSERT_TRUE(r.settings.factory_reset());
  TEST_ASSERT_EQUAL_UINT(1, r.store.erases());
  TEST_ASSERT_EQUAL_UINT(0, r.store.key_count());
  TEST_ASSERT_TRUE(r.settings.net().ssid.empty());
  TEST_ASSERT_TRUE(r.settings.net().psk.empty());
  TEST_ASSERT_EQUAL_UINT8(16, r.settings.unit().min_c);
  TEST_ASSERT_EQUAL_UINT(notified, r.sink.count());  // a reboot follows

  Settings after(r.store, nullptr, kCtx);
  const Settings::LoadReport rep = after.load_all();
  TEST_ASSERT_FALSE(rep.any_fault());
}

static void test_factory_reset_failure_changes_nothing() {
  Rig r;
  r.settings.load_all();
  UnitPatch u;
  u.min_c = 20;
  TEST_ASSERT_TRUE(r.settings.update(u).ok());
  r.store.fail_erase(true);
  TEST_ASSERT_FALSE(r.settings.factory_reset());
  TEST_ASSERT_EQUAL_UINT8(20, r.settings.unit().min_c);
}

static void test_factory_reset_also_unlocks_a_read_only_group() {
  Rig r;
  r.store.put_raw("env", [] {
    std::vector<uint8_t> b = {EnvCodec::kVersion + 1, 1, 2, 3, 4, 0, 0, 0, 0};
    seal_blob(b.data(), 5, b.size());
    return b;
  }());
  r.settings.load_all();
  TEST_ASSERT_TRUE(r.settings.read_only<EnvCodec>());
  TEST_ASSERT_TRUE(r.settings.factory_reset());
  TEST_ASSERT_FALSE(r.settings.read_only<EnvCodec>());
  EnvPatch e;
  e.altitude_m = 5;
  TEST_ASSERT_TRUE(r.settings.update(e).ok());
}

static void test_expanded_base_topic_uses_the_hostname() {
  Rig r;
  r.settings.load_all();
  ExpandedTopic out;
  TEST_ASSERT_TRUE(expand_base_topic(r.settings.mqtt().base_topic.view(),
                                     r.settings.net().hostname.view(), out));
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-0af1b2", out.c_str());
}

static void test_public_views_never_carry_secrets() {
  Rig r;
  r.settings.load_all();
  NetPatch n;
  n.psk = "wifi-secret-1";
  MqttPatch m;
  m.password = "mq-secret";
  TEST_ASSERT_TRUE(r.settings.update(n).ok());
  TEST_ASSERT_TRUE(r.settings.update(m).ok());
  TEST_ASSERT_TRUE(r.settings.view<NetCodec>().psk_set);
  TEST_ASSERT_TRUE(r.settings.view<MqttCodec>().password_set);
  TEST_ASSERT_TRUE(r.settings.view<AuthCodec>().set == false);
}

void run_facade_tests() {
  RUN_TEST(test_load_all_on_empty_store_reports_missing_and_uses_defaults);
  RUN_TEST(test_update_routes_by_patch_type_and_notifies_once_each);
  RUN_TEST(test_failed_updates_never_notify);
  RUN_TEST(test_one_group_failing_does_not_touch_the_others);
  RUN_TEST(test_state_is_committed_before_the_sink_runs);
  RUN_TEST(test_set_sink_after_construction);
  RUN_TEST(test_everything_survives_a_reboot);
  RUN_TEST(test_corruption_is_isolated_to_its_group_and_reported);
  RUN_TEST(test_newer_group_is_read_only_others_stay_writable);
  RUN_TEST(test_factory_reset_erases_and_restores_defaults_silently);
  RUN_TEST(test_factory_reset_failure_changes_nothing);
  RUN_TEST(test_factory_reset_also_unlocks_a_read_only_group);
  RUN_TEST(test_expanded_base_topic_uses_the_hostname);
  RUN_TEST(test_public_views_never_carry_secrets);
}
