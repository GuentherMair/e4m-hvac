#include <unity.h>

#include <cmath>
#include <memory>
#include <string>
#include <string_view>

#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "e4m/tokens.hpp"
#include "mqtt_rig.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using namespace e4m::mqtt_test;

namespace {

// Deterministic xorshift64*, independent of the platform.
class Rng {
 public:
  explicit Rng(uint64_t seed) : s_(seed ? seed : 1) {}
  uint64_t next() {
    s_ ^= s_ >> 12;
    s_ ^= s_ << 25;
    s_ ^= s_ >> 27;
    return s_ * 0x2545F4914F6CDD1Dull;
  }
  uint32_t below(uint32_t n) { return static_cast<uint32_t>(next() >> 33) % n; }

 private:
  uint64_t s_;
};

// Topic each seed is meant for (index into the suffix table below).
const int kSeedTopic[] = {0, 2, 1, 1, 1, 0};
const char* kSeeds[] = {
    R"({"power":"on","mode":"cool","setpoint":22.5,"fan":"2","vane":"swing","wide_vane":"split"})",
    R"({"reboot":true,"debug":{"mqtt_log":true,"packets":false}})",
    R"({"temp":21.5})",
    "21.5",
    "null",
    R"({"setpoint":1e999})",
};

std::string mutate(Rng& rng, std::string s) {
  const uint32_t edits = rng.below(5);  // 0 keeps the valid seed
  for (uint32_t i = 0; i < edits; ++i) {
    switch (rng.below(5)) {
      case 0:
        if (!s.empty()) s[rng.below(static_cast<uint32_t>(s.size()))] =
            static_cast<char>(rng.below(256));
        break;
      case 1:
        if (!s.empty()) s.erase(rng.below(static_cast<uint32_t>(s.size())), 1);
        break;
      case 2:
        s.insert(s.empty() ? 0 : rng.below(static_cast<uint32_t>(s.size())),
                 1, "{}[]\":,0e-.tfn\\u"[rng.below(16)]);
        break;
      case 3:
        if (!s.empty()) s.resize(rng.below(static_cast<uint32_t>(s.size())));
        break;
      default:
        s += s.substr(0, rng.below(8));
        break;
    }
  }
  return s;
}

// Independent oracle: a reboot is only legitimate for an object whose
// "reboot" member is the literal true and which has no other bad part.
bool payload_asks_for_reboot(std::string_view p) {
  json::Document d;
  if (!d.parse(p, json::ParseLimits{96, 6, 512}).ok()) return false;
  const auto v = d.root().get("reboot");
  return d.root().is_object() && v.is_bool() && v.as_bool().value_or(false);
}

void test_hostile_payloads_never_crash_and_never_reboot_by_accident() {
  Rig r;
  r.connect();
  Rng rng(0xC0FFEEull);
  const char* suffixes[] = {"hvac/set", "hvac/remote_temp", "sys/set"};
  for (int i = 0; i < 4000; ++i) {
    std::string payload;
    int seed = -1;
    if (rng.below(4) == 0) {
      const uint32_t n = rng.below(700);
      for (uint32_t k = 0; k < n; ++k) payload += static_cast<char>(rng.below(256));
    } else {
      seed = static_cast<int>(rng.below(6));
      payload = mutate(rng, kSeeds[seed]);
    }
    // Exact-size heap copy: ASan sees any read past the end.
    std::unique_ptr<char[]> heap(new char[payload.size() ? payload.size() : 1]);
    for (size_t k = 0; k < payload.size(); ++k) heap[k] = payload[k];
    const std::string_view view(heap.get(), payload.size());

    const int before = r.sink.reboots;
    const char* suffix = (seed >= 0 && rng.below(10) != 0)
                             ? suffixes[kSeedTopic[seed]]
                             : suffixes[rng.below(3)];
    const bool retained = rng.below(8) == 0;
    r.msg(suffix, view, retained);
    if (r.sink.reboots != before) {
      TEST_ASSERT_FALSE(retained);
      TEST_ASSERT_EQUAL_STRING("sys/set", suffix);
      TEST_ASSERT_TRUE(payload_asks_for_reboot(view));
    }
    if (i % 50 == 0) {
      r.advance_s(1);
      r.settle();
    }
  }
  r.settle();
  TEST_ASSERT_TRUE(r.sink.reboots > 0);  // the oracle branch was exercised
  TEST_ASSERT_TRUE(r.sink.hvac.size() > 10);
  // Bounded memory: every queue stayed within its cap (no crash above) and
  // every accepted hvac command carries a valid MQTT-origin id.
  for (const auto& c : r.sink.hvac) {
    TEST_ASSERT_TRUE(c.cmd_id >= kMqttCmdIdBase);
    TEST_ASSERT_FALSE(c.patch.empty());
    if (c.patch.setpoint_c) TEST_ASSERT_TRUE(std::isfinite(*c.patch.setpoint_c));
  }
  for (const auto& c : r.sink.remote) {
    if (c.clear) continue;
    TEST_ASSERT_TRUE(c.value_c >= kRemoteTempMinC &&
                     c.value_c <= kRemoteTempMaxC);
  }
}

void test_every_published_document_parses_under_random_event_streams() {
  Rig r;
  r.cfg.altitude_m = 300.0f;
  r.b.configure(r.cfg);
  r.connect();
  Rng rng(0xBEEFull);
  for (int i = 0; i < 3000; ++i) {
    switch (rng.below(8)) {
      case 0: {
        HvacSettings s;
        s.power = static_cast<Power>(rng.below(2));
        s.mode = static_cast<Mode>(rng.below(5));
        s.setpoint_c = 16.0f + 0.5f * static_cast<float>(rng.below(31));
        s.fan = static_cast<Fan>(rng.below(6));
        s.vane = static_cast<Vane>(rng.below(7));
        s.wide_vane = static_cast<WideVane>(rng.below(7));
        s.isee = rng.below(2) != 0;
        r.b.on_hvac_settings(s);
        break;
      }
      case 1:
        r.b.on_hvac_status(status(rng.below(5) == 0
                                      ? kNaN
                                      : 10.0f + 0.5f * static_cast<float>(rng.below(60)),
                                  rng.below(2) != 0,
                                  static_cast<uint8_t>(rng.below(256)),
                                  rng.below(2) != 0));
        break;
      case 2:
        r.b.on_hvac_link(rng.below(2) != 0);
        break;
      case 3: {
        EnvReading e = reading(
            -20.0f + static_cast<float>(rng.below(800)) / 10.0f,
            static_cast<float>(rng.below(1000)) / 10.0f,
            90000.0f + static_cast<float>(rng.below(20000)), r.now());
        e.valid_climate = rng.below(6) != 0;
        if (rng.below(2)) {
          e.gas_ohm = static_cast<float>(rng.below(500000));
          e.iaq = static_cast<float>(rng.below(500));
          e.iaq_accuracy = static_cast<uint8_t>(rng.below(4));
          e.valid_iaq = e.iaq_accuracy >= 2;
          e.co2eq_ppm = 400.0f + static_cast<float>(rng.below(2000));
          e.bvoc_ppm = static_cast<float>(rng.below(100)) / 10.0f;
          e.gas_pct = static_cast<float>(rng.below(100));
          e.static_iaq = e.iaq;
        }
        r.b.on_sensor_reading(e);
        break;
      }
      case 4:
        r.b.on_sensor_present({rng.below(3) != 0, SensorKind::Bme688});
        break;
      case 5:
        r.b.on_net_up(static_cast<uint32_t>(rng.next()),
                      static_cast<int8_t>(rng.below(100)) );
        break;
      case 6:
        if (rng.below(10) == 0) {
          r.b.on_link(false);
          r.b.on_link(true);
        }
        break;
      default:
        r.b.on_time_synced(static_cast<int64_t>(rng.below(2000000000)),
                           r.now());
        break;
    }
    r.advance(static_cast<uint64_t>(rng.below(4000000)));
    r.tx.fail_next = rng.below(9) == 0 ? 1 : 0;
    r.settle();
  }
  size_t checked = 0;
  for (const auto& m : r.tx.published) {
    if (m.payload.empty() || m.topic == r.topic("availability") ||
        m.topic == r.topic("env/availability"))
      continue;
    TEST_ASSERT_TRUE_MESSAGE(m.payload.size() <= kMaxDiscoveryPayload,
                             m.topic.c_str());
    Doc d;
    TEST_ASSERT_TRUE_MESSAGE(parse_into(d, m.payload), m.topic.c_str());
    TEST_ASSERT_TRUE_MESSAGE(m.payload.find("nan") == std::string::npos,
                             m.topic.c_str());
    TEST_ASSERT_TRUE_MESSAGE(m.payload.find("inf") == std::string::npos,
                             m.topic.c_str());
    if (m.topic.compare(0, 14, "homeassistant/") != 0) {
      TEST_ASSERT_TRUE_MESSAGE(m.payload.size() <= 512, m.topic.c_str());
    }
    ++checked;
  }
  TEST_ASSERT_TRUE(checked > 100);
}

void test_env_seq_never_goes_backwards_or_skips_under_failures() {
  Rig r;
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.connect();
  Rng rng(7);
  for (int i = 0; i < 400; ++i) {
    r.advance_s(3);
    r.b.on_sensor_reading(reading(20.0f + 0.5f * static_cast<float>(rng.below(20)),
                                  40.0f, 100000.0f, r.now()));
    r.tx.fail_next = rng.below(4) == 0 ? 2 : 0;
    r.settle();
  }
  int64_t prev = 0;
  for (const auto& m : r.tx.published) {
    if (m.topic != r.topic("env/state")) continue;
    Doc d;
    TEST_ASSERT_TRUE(parse_into(d, m.payload));
    const int64_t seq = *d.root().get("seq").as_int64();
    TEST_ASSERT_EQUAL(prev + 1, seq);
    prev = seq;
  }
  TEST_ASSERT_TRUE(prev > 20);
}

}  // namespace

void run_fuzz_tests() {
  RUN_TEST(test_hostile_payloads_never_crash_and_never_reboot_by_accident);
  RUN_TEST(test_every_published_document_parses_under_random_event_streams);
  RUN_TEST(test_env_seq_never_goes_backwards_or_skips_under_failures);
}
