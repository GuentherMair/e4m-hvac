#include <unity.h>

#include <cmath>
#include <cstring>
#include <string>

#include "api_suites.hpp"
#include "e4m/api/product_state.hpp"
#include "e4m/tokens.hpp"
#include "fake_clock.hpp"

using namespace e4m;
using namespace e4m::api;

namespace {

StateSnapshot example() {
  StateSnapshot s;
  s.hvac.link = true;
  s.hvac.have_settings = true;
  s.hvac.have_status = true;
  s.hvac.settings.power = Power::On;
  s.hvac.settings.mode = Mode::Cool;
  s.hvac.settings.setpoint_c = 22.0f;
  s.hvac.settings.fan = Fan::Auto;
  s.hvac.settings.vane = Vane::Auto;
  s.hvac.settings.wide_vane = WideVane::C;
  s.hvac.status.room_temp_c = 23.5f;
  s.hvac.status.operating = true;
  s.hvac.status.compressor_hz = 30;
  s.limits = Limits{16, 31, 1.0f, true, false};
  s.env.present = true;
  s.env.kind = SensorKind::Bme688;
  s.env.has_iaq = true;
  s.env.have_reading = true;
  s.env.reading.t_c = 22.4f;
  s.env.reading.rh_pct = 41.2f;
  s.env.reading.p_pa = 100830.0f;
  s.env.reading.dew_point_c = 8.6f;
  s.env.reading.abs_humidity_gm3 = 8.1f;
  s.env.reading.gas_ohm = 152300.0f;
  s.env.reading.iaq = 48.0f;
  s.env.reading.iaq_accuracy = 3;
  s.env.reading.valid_climate = true;
  s.env.reading.valid_iaq = true;
  s.env.reading.ventilate = 0;
  s.env.reading.humidify = 1;
  s.net.sta_up = true;
  const uint8_t ip[4] = {192, 168, 1, 20};
  std::memcpy(&s.net.ip4, ip, 4);
  s.net.rssi = -58;
  s.net.mqtt = true;
  s.sys.fw = "1.0.0";
  s.sys.uptime_s = 86400;
  s.sys.heap_free = 182000;
  return s;
}

using BigDoc = json::BasicDocument<160>;
const json::ParseLimits kBig{160, 6, 4096};

std::string render(const StateSnapshot& s) {
  char buf[2048];
  const auto j = state_json(s, buf, sizeof buf);
  TEST_ASSERT_TRUE(j.has_value());
  return std::string(*j);
}

const char* kGolden =
    "{\"hvac\":{\"link\":true,\"stale\":false,\"power\":\"on\",\"mode\":"
    "\"cool\",\"setpoint\":22.0,\"fan\":\"auto\",\"vane\":\"auto\","
    "\"wide_vane\":\"c\",\"isee\":false,\"room_temp\":23.5,\"operating\":true,"
    "\"compressor_hz\":30,\"remote_active\":false},\"limits\":{\"min\":16,"
    "\"max\":31,\"step\":1,\"heat\":true,\"extended\":false,"
    "\"display_f\":false},\"env\":{"
    "\"present\":true,\"kind\":\"bme688\",\"temperature\":22.4,\"humidity\":"
    "41.2,\"pressure\":1008.3,\"dew_point\":8.6,\"abs_humidity\":8.1,"
    "\"gas_kohm\":152.3,\"iaq\":48,\"iaq_accuracy\":3,\"ventilate\":false,"
    "\"humidify\":true,\"valid\":{\"climate\":true,\"iaq\":true}},"
    "\"net\":{\"ip\":\"192.168.1.20\",\"rssi\":-58,"
    "\"mqtt\":true,\"ap\":false},\"sys\":{\"fw\":\"1.0.0\",\"uptime_s\":86400,"
    "\"heap_free\":182000,\"setup\":false,\"ota\":\"idle\"}}";

void test_golden_matches_the_spec_example() {
  TEST_ASSERT_EQUAL_STRING(kGolden, render(example()).c_str());
}

void test_golden_parses_back() {
  const std::string j = render(example());
  BigDoc d;
  const json::ParseResult r = d.parse(j, kBig);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_TRUE(d.root().get("hvac").get("link").as_bool().value());
  TEST_ASSERT_EQUAL_FLOAT(22.0f, d.root().get("hvac").get("setpoint").as_float().value());
  TEST_ASSERT_EQUAL_INT64(48, d.root().get("env").get("iaq").as_int64().value());
}

void test_no_sensor() {
  StateSnapshot s = example();
  s.env = EnvSnapshot{};
  const std::string j = render(s);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"env\":{\"present\":false}"));
  TEST_ASSERT_NULL(strstr(j.c_str(), "temperature"));
}

void test_sensor_present_without_a_reading_yet() {
  StateSnapshot s = example();
  s.env.have_reading = false;
  const std::string j = render(s);
  TEST_ASSERT_NOT_NULL(strstr(
      j.c_str(),
      "\"env\":{\"present\":true,\"kind\":\"bme688\",\"valid\":{\"climate\":"
      "false,\"iaq\":false}}"));
}

void test_env4_has_no_iaq_fields() {
  StateSnapshot s = example();
  s.env.kind = SensorKind::Env4;
  s.env.has_iaq = false;
  s.env.reading.gas_ohm = kNaN;
  s.env.reading.iaq = kNaN;
  s.env.reading.iaq_accuracy = 0xFF;
  s.env.reading.valid_iaq = false;
  const std::string j = render(s);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"kind\":\"env4\""));
  TEST_ASSERT_NULL(strstr(j.c_str(), "gas_kohm"));
  TEST_ASSERT_NULL(strstr(j.c_str(), "iaq_accuracy"));
  BigDoc d;
  TEST_ASSERT_TRUE(d.parse(j, kBig).ok());
  TEST_ASSERT_FALSE(d.root().get("env").get("iaq").valid());
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"valid\":{\"climate\":true}"));
  TEST_ASSERT_NULL(strstr(j.c_str(), "\"iaq\""));
}

// No IAQ in the build (ENV IV, or BME688 without BSEC2): valid.iaq does not
// exist, with or without a reading yet.
void test_valid_iaq_exists_only_when_the_build_has_iaq() {
  for (bool has : {true, false}) {
    for (bool reading : {true, false}) {
      StateSnapshot s = example();
      s.env.has_iaq = has;
      s.env.have_reading = reading;
      const std::string j = render(s);  // the document views into it
      BigDoc d;
      TEST_ASSERT_TRUE(d.parse(j, kBig).ok());
      const json::Value valid = d.root().get("env").get("valid");
      TEST_ASSERT_TRUE(valid.get("climate").valid());
      TEST_ASSERT_EQUAL(has, valid.get("iaq").valid());
    }
  }
}

// -1 is unknown: the key is left out, never null; each flag on its own.
void test_demand_flags_are_booleans_or_absent() {
  struct Row {
    int8_t vent;
    int8_t humid;
    const char* want;
  };
  const Row rows[] = {
      {1, 0, "\"ventilate\":true,\"humidify\":false,\"valid\""},
      {-1, 1, "\"iaq_accuracy\":3,\"humidify\":true,\"valid\""},
      {0, -1, "\"iaq_accuracy\":3,\"ventilate\":false,\"valid\""},
      {-1, -1, "\"iaq_accuracy\":3,\"valid\""},
  };
  for (const Row& row : rows) {
    StateSnapshot s = example();
    s.env.reading.ventilate = row.vent;
    s.env.reading.humidify = row.humid;
    const std::string j = render(s);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(j.c_str(), row.want), row.want);
    BigDoc d;
    TEST_ASSERT_TRUE(d.parse(j, kBig).ok());
    const json::Value env = d.root().get("env");
    TEST_ASSERT_EQUAL(row.vent >= 0, env.get("ventilate").valid());
    TEST_ASSERT_EQUAL(row.humid >= 0, env.get("humidify").valid());
  }
}

void test_demand_flags_need_a_reading() {
  StateSnapshot s = example();
  s.env.have_reading = false;
  std::string j = render(s);
  TEST_ASSERT_NULL(strstr(j.c_str(), "ventilate"));
  TEST_ASSERT_NULL(strstr(j.c_str(), "humidify"));
  s = example();
  s.env.present = false;
  j = render(s);
  TEST_ASSERT_NULL(strstr(j.c_str(), "ventilate"));
}

void test_never_prints_nan_inf_or_null() {
  StateSnapshot s = example();
  s.hvac.status.room_temp_c = kNaN;
  s.hvac.settings.setpoint_c = INFINITY;
  s.env.reading.t_c = kNaN;
  s.env.reading.rh_pct = -INFINITY;
  s.env.reading.p_pa = kNaN;
  s.env.reading.dew_point_c = kNaN;
  s.env.reading.abs_humidity_gm3 = INFINITY;
  s.env.reading.gas_ohm = kNaN;
  s.env.reading.iaq = kNaN;
  const std::string j = render(s);
  for (const char* bad : {"nan", "NaN", "inf", "Inf", "null", "room_temp",
                          "setpoint", "temperature", "humidity", "pressure",
                          "dew_point", "abs_humidity", "gas_kohm"}) {
    TEST_ASSERT_NULL_MESSAGE(strstr(j.c_str(), bad), bad);
  }
  BigDoc d;
  TEST_ASSERT_TRUE(d.parse(j, kBig).ok());
}

void test_the_humidity_gate_is_named_or_omitted() {
  StateSnapshot s = example();
  for (const auto& row : {std::pair<RhGate, const char*>{RhGate::Active, "active"},
                          {RhGate::NoSource, "no_source"},
                          {RhGate::NoValue, "no_value"},
                          {RhGate::Warm, "warm"},
                          {RhGate::Summer, "summer"},
                          {RhGate::NoClock, "no_clock"}}) {
    s.env.reading.rh_gate = row.first;
    const std::string want = std::string("\"vent_rh\":\"") + row.second + "\"";
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(render(s).c_str(), want.c_str()), row.second);
  }
  s.env.reading.rh_gate = RhGate::Unknown;
  TEST_ASSERT_NULL(strstr(render(s).c_str(), "vent_rh"));
  s.env.reading.rh_gate = RhGate::Warm;
  s.env.have_reading = false;  // no reading, nothing to show
  TEST_ASSERT_NULL(strstr(render(s).c_str(), "vent_rh"));
}

void test_the_outdoor_temperature_is_shown_only_when_known() {
  StateSnapshot s = example();
  s.env.reading.outdoor_c = -3.54f;
  TEST_ASSERT_NOT_NULL(strstr(
      render(s).c_str(), "\"humidify\":true,\"outdoor\":-3.5,\"valid\""));
  s.env.reading.outdoor_c = 21.0f;
  TEST_ASSERT_NOT_NULL(strstr(render(s).c_str(), "\"outdoor\":21.0,"));
  s.env.reading.outdoor_c = kNaN;
  TEST_ASSERT_NULL(strstr(render(s).c_str(), "outdoor"));
  s.env.have_reading = false;  // no reading, nothing to show
  s.env.reading.outdoor_c = 5.0f;
  TEST_ASSERT_NULL(strstr(render(s).c_str(), "outdoor"));
}

void test_the_clock_is_reported_only_when_it_is_valid() {
  StateSnapshot s = example();
  s.sys.epoch_s = 1768478400;
  s.sys.utc_offset_min = 60;
  const std::string j = render(s);
  TEST_ASSERT_NOT_NULL(strstr(
      j.c_str(),
      "\"ota\":\"idle\",\"time\":{\"epoch\":1768478400,\"offset_min\":60,"
      "\"clock_12h\":false}}}"));
  BigDoc d;
  TEST_ASSERT_TRUE(d.parse(j, kBig).ok());
  TEST_ASSERT_EQUAL_INT64(
      1768478400, d.root().get("sys").get("time").get("epoch").as_int64().value());
  s.sys.utc_offset_min = -345;
  s.sys.clock_12h = true;
  TEST_ASSERT_NOT_NULL(strstr(render(s).c_str(),
                              "\"offset_min\":-345,\"clock_12h\":true}"));
  s.sys.epoch_s = 0;
  TEST_ASSERT_NULL(strstr(render(s).c_str(), "\"time\""));
  TEST_ASSERT_EQUAL_STRING(kGolden, render(example()).c_str());
}

void test_hvac_never_connected() {
  StateSnapshot s;
  const std::string j = render(s);
  TEST_ASSERT_EQUAL_STRING(
      "{\"hvac\":{\"link\":false,\"stale\":false,\"remote_active\":false},"
      "\"limits\":{\"min\":16,\"max\":31,\"step\":1,\"heat\":true,"
      "\"extended\":false,\"display_f\":false},\"env\":{\"present\":false},\"net\":{\"mqtt\":false,"
      "\"ap\":false},\"sys\":{\"fw\":\"\",\"uptime_s\":0,\"heap_free\":0,"
      "\"setup\":false,\"ota\":\"idle\"}}",
      j.c_str());
}

void test_hvac_link_lost_keeps_last_values_flagged_stale() {
  StateSnapshot s = example();
  s.hvac.link = false;
  s.hvac.stale = true;
  s.hvac.status.remote_active = true;
  const std::string j = render(s);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "{\"link\":false,\"stale\":true,\"power\":\"on\""));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"remote_active\":true}"));
}

void test_hvac_settings_without_status() {
  StateSnapshot s = example();
  s.hvac.have_status = false;
  s.hvac.status.remote_active = false;
  const std::string j = render(s);
  TEST_ASSERT_NULL(strstr(j.c_str(), "operating"));
  TEST_ASSERT_NULL(strstr(j.c_str(), "compressor_hz"));
  TEST_ASSERT_NULL(strstr(j.c_str(), "room_temp"));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"isee\":false,\"remote_active\":false}"));
}

void test_every_enum_value_renders_as_its_token() {
  for (int p = 0; p <= 1; ++p) {
    for (int m = 0; m <= 4; ++m) {
      for (int f = 0; f <= 5; ++f) {
        StateSnapshot s = example();
        s.hvac.settings.power = static_cast<Power>(p);
        s.hvac.settings.mode = static_cast<Mode>(m);
        s.hvac.settings.fan = static_cast<Fan>(f);
        s.hvac.settings.vane = static_cast<Vane>(f);
        s.hvac.settings.wide_vane = static_cast<WideVane>(f);
        BigDoc d;
        const std::string j = render(s);
        TEST_ASSERT_TRUE(d.parse(j, kBig).ok());
        const json::Value h = d.root().get("hvac");
        TEST_ASSERT_TRUE(h.get("power").equals(to_token(s.hvac.settings.power)));
        TEST_ASSERT_TRUE(h.get("mode").equals(to_token(s.hvac.settings.mode)));
        TEST_ASSERT_TRUE(h.get("fan").equals(to_token(s.hvac.settings.fan)));
        TEST_ASSERT_TRUE(h.get("vane").equals(to_token(s.hvac.settings.vane)));
        TEST_ASSERT_TRUE(h.get("wide_vane").equals(to_token(s.hvac.settings.wide_vane)));
      }
    }
  }
  // A wild value has no token: the field is omitted, not emitted empty.
  StateSnapshot s = example();
  s.hvac.settings.mode = static_cast<Mode>(99);
  const std::string j = render(s);
  TEST_ASSERT_NULL(strstr(j.c_str(), "\"mode\""));
  TEST_ASSERT_NULL(strstr(j.c_str(), "\"\""));
}

void test_limits_variants() {
  StateSnapshot s = example();
  s.limits = Limits{18, 28, 0.5f, false, true};
  const std::string j = render(s);
  TEST_ASSERT_NOT_NULL(strstr(
      j.c_str(),
      "\"limits\":{\"min\":18,\"max\":28,\"step\":0.5,\"heat\":false,"
      "\"extended\":true,\"display_f\":false}"));
}

void test_limits_report_the_display_unit() {
  StateSnapshot s = example();
  s.display_f = true;
  TEST_ASSERT_NOT_NULL(strstr(render(s).c_str(), "\"display_f\":true}"));
  s.display_f = false;
  TEST_ASSERT_NOT_NULL(strstr(render(s).c_str(), "\"display_f\":false}"));
}

void test_setpoint_and_temperature_decimals() {
  StateSnapshot s = example();
  s.hvac.settings.setpoint_c = 21.5f;
  s.hvac.status.room_temp_c = -12.25f;  // half away from zero at 1 decimal
  const std::string j = render(s);
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"setpoint\":21.5"));
  TEST_ASSERT_NOT_NULL(strstr(j.c_str(), "\"room_temp\":-12.3"));
}

void test_net_variants() {
  StateSnapshot s = example();
  s.net = NetSnapshot{};
  s.net.ap = true;
  TEST_ASSERT_NOT_NULL(strstr(render(s).c_str(), "\"net\":{\"mqtt\":false,\"ap\":true}"));
  s.net.sta_up = true;
  s.net.ip4 = 0;
  s.net.rssi = -127;
  TEST_ASSERT_NOT_NULL(strstr(
      render(s).c_str(), "\"net\":{\"ip\":\"0.0.0.0\",\"rssi\":-127,"));
  const uint8_t ip[4] = {255, 255, 255, 255};
  std::memcpy(&s.net.ip4, ip, 4);
  TEST_ASSERT_NOT_NULL(strstr(render(s).c_str(), "\"ip\":\"255.255.255.255\""));
}

void test_sys_ota_tokens() {
  const char* want[] = {"idle", "receiving", "verifying", "done", "failed"};
  for (int i = 0; i < 5; ++i) {
    StateSnapshot s = example();
    s.sys.ota = static_cast<OtaState>(i);
    s.sys.setup = true;
    const std::string j = render(s);
    const std::string t = std::string("\"setup\":true,\"ota\":\"") + want[i] + "\"}";
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(j.c_str(), t.c_str()), want[i]);
  }
}

void test_extreme_values_fit_one_sse_frame() {
  StateSnapshot s = example();
  s.hvac.settings.power = Power::On;
  s.hvac.settings.mode = Mode::Auto;
  s.hvac.settings.fan = Fan::Quiet;
  s.hvac.settings.vane = Vane::Swing;
  s.hvac.settings.wide_vane = WideVane::Split;
  s.hvac.settings.setpoint_c = -1234.5f;
  s.hvac.status.room_temp_c = -1234.5f;
  s.hvac.status.compressor_hz = 255;
  s.env.reading.t_c = -1234.5f;
  s.env.reading.rh_pct = 100.0f;
  s.env.reading.p_pa = 1e9f;
  s.env.reading.dew_point_c = -1234.5f;
  s.env.reading.abs_humidity_gm3 = 1234.5f;
  s.env.reading.gas_ohm = 1e9f;
  s.env.reading.iaq = 500.0f;
  s.env.reading.ventilate = 0;  // "false" is the longer word
  s.env.reading.humidify = 0;
  s.net.rssi = -128;
  s.net.mqtt = true;
  s.net.ap = true;
  s.sys.fw = "123.456.789-extra";
  s.sys.uptime_s = UINT64_MAX;
  s.sys.heap_free = UINT32_MAX;
  s.sys.ota = OtaState::Verifying;
  const uint8_t ip[4] = {255, 255, 255, 255};
  std::memcpy(&s.net.ip4, ip, 4);
  const std::string j = render(s);
  TEST_ASSERT_TRUE(j.size() + 19 <= kSseMessageMax);
  TEST_ASSERT_TRUE(j.size() + 19 <= kResponseBodyMax);
}

void test_buffer_too_small_gives_nullopt() {
  const StateSnapshot s = example();
  const std::string full = render(s);
  char buf[2048];
  TEST_ASSERT_TRUE(state_json(s, buf, full.size() + 1).has_value());
  for (size_t cap : {size_t{0}, size_t{1}, size_t{50}, full.size()}) {
    TEST_ASSERT_FALSE(state_json(s, buf, cap).has_value());
  }
  TEST_ASSERT_FALSE(state_json(s, nullptr, 0).has_value());
}

void test_cmd_events() {
  struct C {
    CmdResult r;
    CmdReason why;
    const char* json;
  };
  const C cases[] = {
      {CmdResult::Applied, CmdReason::None, "{\"id\":7,\"ok\":true}"},
      {CmdResult::Rejected, CmdReason::Range,
       "{\"id\":7,\"ok\":false,\"error\":\"range\"}"},
      {CmdResult::Rejected, CmdReason::Unsupported,
       "{\"id\":7,\"ok\":false,\"error\":\"unsupported\"}"},
      {CmdResult::Rejected, CmdReason::Invalid,
       "{\"id\":7,\"ok\":false,\"error\":\"invalid\"}"},
      {CmdResult::Failed, CmdReason::Link,
       "{\"id\":7,\"ok\":false,\"error\":\"link\"}"},
      {CmdResult::Failed, CmdReason::Timeout,
       "{\"id\":7,\"ok\":false,\"error\":\"timeout\"}"},
      {CmdResult::Failed, CmdReason::Mismatch,
       "{\"id\":7,\"ok\":false,\"error\":\"mismatch\"}"},
      {CmdResult::Failed, CmdReason::None,
       "{\"id\":7,\"ok\":false,\"error\":\"failed\"}"},
  };
  for (const C& c : cases) {
    fakes::FakeClock clk;
    SseHub hub(clk);
    const SseOpen a = hub.open();
    TEST_ASSERT_TRUE(publish_cmd(hub, 7, c.r, c.why));
    const std::string want = std::string("event: cmd\ndata: ") + c.json + "\n\n";
    TEST_ASSERT_EQUAL_STRING(want.c_str(), std::string(hub.front(a.id)).c_str());
  }
}

void test_hvac_env_state_events() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const StateSnapshot s = example();
  TEST_ASSERT_TRUE(publish_hvac(hub, s.hvac));
  TEST_ASSERT_TRUE(publish_env(hub, s.env));
  TEST_ASSERT_TRUE(publish_state(hub, s));
  const std::string h(hub.front(a.id));
  hub.pop(a.id);
  TEST_ASSERT_TRUE(h.rfind("event: hvac\ndata: {\"link\":true,\"stale\":false,", 0) == 0);
  const std::string e(hub.front(a.id));
  hub.pop(a.id);
  TEST_ASSERT_TRUE(e.rfind("event: env\ndata: {\"present\":true,\"kind\":\"bme688\",", 0) == 0);
  TEST_ASSERT_TRUE(e.find("\"ventilate\":false,\"humidify\":true") !=
                   std::string::npos);
  const std::string st(hub.front(a.id));
  TEST_ASSERT_EQUAL_STRING((std::string("event: state\ndata: ") + kGolden + "\n\n").c_str(),
                           st.c_str());
}

void test_open_stream_sends_the_state_first() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const StateSnapshot s = example();
  const SseOpen a = open_stream(hub, s);
  TEST_ASSERT_TRUE(a.id != 0);
  TEST_ASSERT_EQUAL_UINT(1, hub.pending(a.id));
  TEST_ASSERT_EQUAL_STRING((std::string("event: state\ndata: ") + kGolden + "\n\n").c_str(),
                           std::string(hub.front(a.id)).c_str());
  // Later events follow it.
  hub.publish("hvac", "{}");
  TEST_ASSERT_EQUAL_UINT(2, hub.pending(a.id));
  // Three more streams: the first one is evicted and reported.
  open_stream(hub, s);
  open_stream(hub, s);
  const SseOpen d = open_stream(hub, s);
  TEST_ASSERT_EQUAL_UINT(a.id, d.evicted);
  TEST_ASSERT_FALSE(hub.is_open(a.id));
  TEST_ASSERT_EQUAL_UINT(1, hub.pending(d.id));
}

void test_sse_retry_preamble() {
  TEST_ASSERT_TRUE(kSseRetryPreamble == "retry: 3000\n\n");
}

}  // namespace

void run_state_tests() {
  RUN_TEST(test_golden_matches_the_spec_example);
  RUN_TEST(test_golden_parses_back);
  RUN_TEST(test_no_sensor);
  RUN_TEST(test_sensor_present_without_a_reading_yet);
  RUN_TEST(test_env4_has_no_iaq_fields);
  RUN_TEST(test_valid_iaq_exists_only_when_the_build_has_iaq);
  RUN_TEST(test_demand_flags_are_booleans_or_absent);
  RUN_TEST(test_demand_flags_need_a_reading);
  RUN_TEST(test_never_prints_nan_inf_or_null);
  RUN_TEST(test_the_outdoor_temperature_is_shown_only_when_known);
  RUN_TEST(test_the_humidity_gate_is_named_or_omitted);
  RUN_TEST(test_the_clock_is_reported_only_when_it_is_valid);
  RUN_TEST(test_hvac_never_connected);
  RUN_TEST(test_hvac_link_lost_keeps_last_values_flagged_stale);
  RUN_TEST(test_hvac_settings_without_status);
  RUN_TEST(test_every_enum_value_renders_as_its_token);
  RUN_TEST(test_limits_variants);
  RUN_TEST(test_limits_report_the_display_unit);
  RUN_TEST(test_setpoint_and_temperature_decimals);
  RUN_TEST(test_net_variants);
  RUN_TEST(test_sys_ota_tokens);
  RUN_TEST(test_extreme_values_fit_one_sse_frame);
  RUN_TEST(test_buffer_too_small_gives_nullopt);
  RUN_TEST(test_cmd_events);
  RUN_TEST(test_hvac_env_state_events);
  RUN_TEST(test_open_stream_sends_the_state_first);
  RUN_TEST(test_sse_retry_preamble);
}
