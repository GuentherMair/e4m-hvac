#include <unity.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "e4m/settings/blob.hpp"
#include "e4m/settings/group_auth.hpp"
#include "e4m/settings/group_env.hpp"
#include "e4m/settings/group_mqtt.hpp"
#include "e4m/settings/group_net.hpp"
#include "e4m/settings/group_store.hpp"
#include "e4m/settings/group_unit.hpp"
#include "e4m/types.hpp"
#include "settings_fake_sink.hpp"
#include "settings_fake_store.hpp"

using namespace e4m::settings;
using e4m::fakes::FakeStore;
using e4m::fakes::RecordingSink;

namespace {

const DeviceContext kRobustCtx{{1, 2, 3, 4, 5, 6}};

// Deterministic generator so failures reproduce.
struct Lcg {
  uint32_t s = 12345;
  uint32_t next() {
    s = s * 1664525u + 1013904223u;
    return s >> 8;
  }
};

template <class C>
std::vector<uint8_t> stored_non_default(const typename C::Patch& patch) {
  FakeStore store;
  GroupStore<C> g(store, nullptr, kRobustCtx);
  g.load();
  TEST_ASSERT_TRUE(g.update(patch).ok());
  TEST_ASSERT_FALSE(g.get() == C::defaults(kRobustCtx));
  return store.raw(C::kKey);
}

template <class C>
void every_flipped_byte_falls_back(const typename C::Patch& patch) {
  const std::vector<uint8_t> good = stored_non_default<C>(patch);
  for (size_t pos = 0; pos < good.size(); ++pos) {
    for (uint8_t mask : {uint8_t{0x01}, uint8_t{0x10}, uint8_t{0x80},
                         uint8_t{0xFF}}) {
      FakeStore store;
      store.put_raw(C::kKey, good);
      store.flip(C::kKey, pos, mask);
      GroupStore<C> g(store, nullptr, kRobustCtx);
      TEST_ASSERT_EQUAL_INT(static_cast<int>(LoadStatus::BadCrc),
                            static_cast<int>(g.load()));
      TEST_ASSERT_TRUE(g.get() == C::defaults(kRobustCtx));
      TEST_ASSERT_FALSE(g.read_only());
    }
  }
}

// Mutated payloads carry a valid CRC, so only the value rules guard them.
template <class C, class Invariant>
void mutated_payloads_never_load_invalid_values(
    const typename C::Patch& patch, Invariant invariant) {
  const std::vector<uint8_t> good = stored_non_default<C>(patch);
  const std::vector<uint8_t> base(good.begin() + 1, good.end() - 4);
  Lcg rng;
  size_t accepted = 0;
  for (int i = 0; i < 4000; ++i) {
    std::vector<uint8_t> p = base;
    const int edits = 1 + static_cast<int>(rng.next() % 3);
    for (int k = 0; k < edits; ++k) {
      p[rng.next() % p.size()] = static_cast<uint8_t>(rng.next());
    }
    const uint32_t shape = rng.next() % 4;
    const size_t delta = 1 + rng.next() % 4;
    if (shape == 1 && p.size() > delta) p.resize(p.size() - delta);
    if (shape == 2) p.insert(p.end(), delta, static_cast<uint8_t>(rng.next()));

    std::vector<uint8_t> blob(1 + p.size() + 4);
    blob[0] = C::kVersion;
    std::memcpy(blob.data() + 1, p.data(), p.size());
    seal_blob(blob.data(), 1 + p.size(), blob.size());

    FakeStore store;
    store.put_raw(C::kKey, blob);
    GroupStore<C> g(store, nullptr, kRobustCtx);
    const LoadStatus st = g.load();
    TEST_ASSERT_FALSE(g.read_only());
    if (st == LoadStatus::Ok) {
      ++accepted;
      TEST_ASSERT_TRUE(invariant(g.get()));
      uint8_t out[C::kMaxPayload];
      const size_t n = C::serialize(g.get(), out, sizeof out);
      TEST_ASSERT_EQUAL_UINT(p.size(), n);  // canonical form only
      TEST_ASSERT_EQUAL_MEMORY(p.data(), out, n);
    } else {
      TEST_ASSERT_TRUE(st == LoadStatus::BadPayload ||
                       st == LoadStatus::Oversized);
      TEST_ASSERT_TRUE(g.get() == C::defaults(kRobustCtx));
    }
  }
  TEST_ASSERT_TRUE(accepted > 0);  // the mutations do reach valid values
}

NetPatch net_patch() {
  NetPatch p;
  p.hostname = "kitchen";
  p.ssid = "wifi";
  p.psk = "passphrase1";
  p.ntp_server = "ntp.example.org";
  return p;
}

MqttPatch mqtt_patch() {
  MqttPatch p;
  p.host = "broker.local";
  p.port = 8883;
  p.user = "u";
  p.password = "p";
  p.base_topic = "a/{host}";
  p.discovery = false;
  p.discovery_prefix = "ha";
  p.env_interval_s = 60;
  return p;
}

UnitPatch unit_patch() {
  UnitPatch p;
  p.display_f = true;
  p.min_c = 18;
  p.max_c = 28;
  p.step = 0.5f;
  p.heat_supported = false;
  p.led_enabled = false;
  p.remote_temp_timeout_s = 600;
  return p;
}

EnvPatch env_patch() {
  EnvPatch p;
  p.temp_offset_c = 1.5f;
  p.altitude_m = 100;
  p.vent_iaq_on = 200;
  p.vent_iaq_off = 120;
  p.vent_rh_on = 70;
  p.vent_rh_off = 55;
  p.humid_rh_on = 30;
  p.humid_rh_off = 45;
  p.demand_dwell_s = 120;
  return p;
}

const uint8_t kAuthBytes[20] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
                                11, 12, 13, 14, 15, 16, 17, 18, 19, 20};

}  // namespace

static void test_every_group_survives_corruption_at_every_byte() {
  every_flipped_byte_falls_back<NetCodec>(net_patch());
  every_flipped_byte_falls_back<MqttCodec>(mqtt_patch());
  every_flipped_byte_falls_back<UnitCodec>(unit_patch());
  every_flipped_byte_falls_back<EnvCodec>(env_patch());
  every_flipped_byte_falls_back<AuthCodec>(AuthPatch{kAuthBytes, 20});
}

static void test_mutated_net_payloads() {
  mutated_payloads_never_load_invalid_values<NetCodec>(
      net_patch(), [](const NetSettings& v) {
        return !check_hostname(v.hostname.view()) &&
               !check_text(v.ssid.view(), kSsidMax) &&
               !check_psk(v.psk.view()) &&
               !check_host(v.ntp_server.view(), kHostMax);
      });
}

static void test_mutated_mqtt_payloads() {
  mutated_payloads_never_load_invalid_values<MqttCodec>(
      mqtt_patch(), [](const MqttSettings& v) {
        return !check_host(v.host.view(), kHostMax) && v.port >= 1 &&
               !check_text(v.user.view(), kCredentialMax) &&
               !check_text(v.password.view(), kCredentialMax) &&
               !check_base_topic(v.base_topic.view()) &&
               !check_topic_safe(v.discovery_prefix.view(), kPrefixMax) &&
               v.env_interval_s >= 10 && v.env_interval_s <= 300;
      });
}

static void test_mutated_unit_payloads() {
  mutated_payloads_never_load_invalid_values<UnitCodec>(
      unit_patch(), [](const UnitSettings& v) {
        return v.min_c >= 16 && v.max_c <= 31 && v.min_c <= v.max_c &&
               v.remote_temp_timeout_s >= 30 && v.remote_temp_timeout_s <= 3600;
      });
}

static void test_mutated_env_payloads() {
  mutated_payloads_never_load_invalid_values<EnvCodec>(
      env_patch(), [](const EnvSettings& v) {
        return v.temp_offset_c >= -10.0f && v.temp_offset_c <= 10.0f &&
               v.altitude_m >= -500 && v.altitude_m <= 5000 &&
               v.vent_iaq_on >= 50 && v.vent_iaq_on <= 400 &&
               v.vent_iaq_off >= 25 && v.vent_iaq_off <= 350 &&
               v.vent_iaq_off < v.vent_iaq_on && v.vent_rh_on >= 50 &&
               v.vent_rh_on <= 90 && v.vent_rh_off >= 40 &&
               v.vent_rh_off <= 85 && v.vent_rh_off < v.vent_rh_on &&
               v.humid_rh_on >= 15 && v.humid_rh_on <= 50 &&
               v.humid_rh_off >= 20 && v.humid_rh_off <= 60 &&
               v.humid_rh_off > v.humid_rh_on && v.demand_dwell_s <= 3600;
      });
}

static void test_mutated_auth_payloads() {
  mutated_payloads_never_load_invalid_values<AuthCodec>(
      AuthPatch{kAuthBytes, 20},
      [](const AuthRecord& v) { return v.len >= 1 && v.len <= kAuthMax; });
}

struct Hostile {
  std::string in;
  ErrorCode code;
};

static void test_hostile_hostnames_are_rejected_by_the_net_group() {
  const Hostile rows[] = {
      {"", ErrorCode::Required},
      {std::string(33, 'a'), ErrorCode::Length},
      {"UPPER", ErrorCode::Format},
      {"-lead", ErrorCode::Format},
      {"trail-", ErrorCode::Format},
      {"a+b", ErrorCode::Format},
      {"a#b", ErrorCode::Format},
      {"$a", ErrorCode::Format},
      {"caf\xC3\xA9", ErrorCode::Format},
      {std::string("a\0b", 3), ErrorCode::Format},
      {"a.b", ErrorCode::Format},
      {"a b", ErrorCode::Format},
  };
  for (const Hostile& h : rows) {
    NetPatch p;
    p.hostname = h.in;
    Errors e;
    NetCodec::validate(NetCodec::defaults(kRobustCtx), p, e);
    TEST_ASSERT_EQUAL_UINT(1, e.size());
    TEST_ASSERT_TRUE(e.has("hostname", h.code));
  }
}

static void test_hostile_base_topics_are_rejected_by_the_mqtt_group() {
  const Hostile rows[] = {
      {"", ErrorCode::Required},
      {std::string(65, 'a'), ErrorCode::Length},
      {"#", ErrorCode::Format},
      {"a/#", ErrorCode::Format},
      {"+/x", ErrorCode::Format},
      {"$SYS/broker", ErrorCode::Format},
      {"x/\xC3\xA9", ErrorCode::Format},
      {std::string("x\0y", 3), ErrorCode::Format},
      {"/lead", ErrorCode::Format},
      {"trail/", ErrorCode::Format},
      {"a//b", ErrorCode::Format},
      {"{host", ErrorCode::Format},
      {"{host}{host}", ErrorCode::Format},
      {"with space", ErrorCode::Format},
  };
  for (const Hostile& h : rows) {
    MqttPatch p;
    p.base_topic = h.in;
    Errors e;
    MqttCodec::validate(MqttCodec::defaults(kRobustCtx), p, e);
    TEST_ASSERT_EQUAL_UINT(1, e.size());
    TEST_ASSERT_TRUE(e.has("base_topic", h.code));
  }
}

static void test_status_names_are_defined() {
  for (int i = 0; i <= static_cast<int>(LoadStatus::BadPayload); ++i) {
    TEST_ASSERT_TRUE(std::strcmp(to_string(static_cast<LoadStatus>(i)), "?") !=
                     0);
  }
  for (int i = 0; i <= static_cast<int>(Status::StoreFailed); ++i) {
    TEST_ASSERT_TRUE(std::strcmp(to_string(static_cast<Status>(i)), "?") != 0);
  }
  for (int i = 0; i <= static_cast<int>(ErrorCode::Cross); ++i) {
    TEST_ASSERT_TRUE(std::strcmp(to_string(static_cast<ErrorCode>(i)), "?") !=
                     0);
  }
}

void run_robust_tests() {
  RUN_TEST(test_every_group_survives_corruption_at_every_byte);
  RUN_TEST(test_mutated_net_payloads);
  RUN_TEST(test_mutated_mqtt_payloads);
  RUN_TEST(test_mutated_unit_payloads);
  RUN_TEST(test_mutated_env_payloads);
  RUN_TEST(test_mutated_auth_payloads);
  RUN_TEST(test_hostile_hostnames_are_rejected_by_the_net_group);
  RUN_TEST(test_hostile_base_topics_are_rejected_by_the_mqtt_group);
  RUN_TEST(test_status_names_are_defined);
}
