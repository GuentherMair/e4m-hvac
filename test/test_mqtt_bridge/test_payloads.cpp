#include <unity.h>

#include <array>
#include <cmath>
#include <string>
#include <cstring>
#include <string_view>

#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/product_payloads.hpp"
#include "e4m/sensors/derived.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;

namespace {

struct Out {
  std::array<char, 512> buf{};
  json::Writer w{buf};
};

HvacSettings settings_cool() {
  HvacSettings s;
  s.power = Power::On;
  s.mode = Mode::Cool;
  s.setpoint_c = 22.0f;
  s.fan = Fan::Auto;
  s.vane = Vane::Auto;
  s.wide_vane = WideVane::C;
  s.isee = false;
  return s;
}

HvacStatus status_running() {
  HvacStatus st;
  st.room_temp_c = 23.5f;
  st.operating = true;
  st.compressor_hz = 30;
  st.remote_active = false;
  return st;
}

void test_hvac_state_golden_matches_the_spec_example() {
  const HvacSettings s = settings_cool();
  const HvacStatus st = status_running();
  Out o;
  TEST_ASSERT_TRUE(write_hvac_state(o.w, {true, &s, &st}));
  TEST_ASSERT_EQUAL_STRING(
      R"({"link":true,"power":"on","mode":"cool","setpoint":22.0,"fan":"auto",)"
      R"("vane":"auto","wide_vane":"c","isee":false,"room_temp":23.5,)"
      R"("operating":true,"compressor_hz":30,"remote_active":false})",
      o.w.c_str());
}

void test_hvac_state_unknown_before_any_report_has_no_fields() {
  Out o;
  TEST_ASSERT_TRUE(write_hvac_state(o.w, {false, nullptr, nullptr}));
  TEST_ASSERT_EQUAL_STRING(R"({"link":false})", o.w.c_str());
  Out o2;
  TEST_ASSERT_TRUE(write_hvac_state(o2.w, {true, nullptr, nullptr}));
  TEST_ASSERT_EQUAL_STRING(R"({"link":true})", o2.w.c_str());
}

void test_hvac_state_stale_keeps_last_values() {
  const HvacSettings s = settings_cool();
  const HvacStatus st = status_running();
  Out o;
  TEST_ASSERT_TRUE(write_hvac_state(o.w, {false, &s, &st}));
  TEST_ASSERT_EQUAL_STRING(
      R"({"link":false,"power":"on","mode":"cool","setpoint":22.0,"fan":"auto",)"
      R"("vane":"auto","wide_vane":"c","isee":false,"room_temp":23.5,)"
      R"("operating":true,"compressor_hz":30,"remote_active":false,)"
      R"("stale":true})",
      o.w.c_str());
}

void test_hvac_state_omits_nan_and_formats_half_degrees() {
  HvacSettings s = settings_cool();
  s.setpoint_c = 22.5f;
  s.isee = true;
  HvacStatus st = status_running();
  st.room_temp_c = kNaN;
  st.compressor_hz = 255;
  st.remote_active = true;
  Out o;
  TEST_ASSERT_TRUE(write_hvac_state(o.w, {true, &s, &st}));
  TEST_ASSERT_EQUAL_STRING(
      R"({"link":true,"power":"on","mode":"cool","setpoint":22.5,"fan":"auto",)"
      R"("vane":"auto","wide_vane":"c","isee":true,)"
      R"("operating":true,"compressor_hz":255,"remote_active":true})",
      o.w.c_str());
  TEST_ASSERT_NULL(strstr(o.w.c_str(), "nan"));
}

void test_hvac_state_every_token_is_lower_case() {
  HvacSettings s;
  s.power = Power::Off;
  s.mode = Mode::Heat;
  s.fan = Fan::L4;
  s.vane = Vane::Swing;
  s.wide_vane = WideVane::Swing;
  Out o;
  TEST_ASSERT_TRUE(write_hvac_state(o.w, {true, &s, nullptr}));
  TEST_ASSERT_EQUAL_STRING(
      R"({"link":true,"power":"off","mode":"heat","setpoint":22.0,"fan":"4",)"
      R"("vane":"swing","wide_vane":"swing","isee":false})",
      o.w.c_str());
}

void test_hvac_state_fits_the_state_budget_in_the_worst_case() {
  HvacSettings s = settings_cool();
  s.setpoint_c = -100.5f;
  HvacStatus st = status_running();
  st.room_temp_c = -100.5f;
  std::array<char, kMaxStatePayload + 1> big{};
  json::Writer w(big);
  TEST_ASSERT_TRUE(write_hvac_state(w, {false, &s, &st}));
  TEST_ASSERT_TRUE(w.size() <= kMaxStatePayload);
}

void test_hvac_state_overflow_reports_failure() {
  const HvacSettings s = settings_cool();
  std::array<char, 40> tiny{};
  json::Writer w(tiny);
  TEST_ASSERT_FALSE(write_hvac_state(w, {true, &s, nullptr}));
}

EnvReading full_reading() {
  EnvReading r;
  r.t_c = 22.4f;
  r.rh_pct = 41.2f;
  r.p_pa = 100830.0f;
  r.gas_ohm = 152300.0f;
  r.iaq = 48.0f;
  r.static_iaq = 52.0f;
  r.co2eq_ppm = 520.0f;
  r.bvoc_ppm = 0.6f;
  r.gas_pct = 71.0f;
  r.dew_point_c = 8.6f;
  r.abs_humidity_gm3 = 8.1f;
  r.iaq_accuracy = 3;
  r.valid_climate = true;
  r.valid_iaq = true;
  r.ventilate = 0;
  r.humidify = 0;
  r.at_us = 3600ull * 1000000ull;
  return r;
}

void test_env_state_golden_full_bsec_document() {
  const EnvReading r = full_reading();
  Out o;
  EnvDocInput in;
  in.reading = &r;
  in.seq = 1042;
  in.ts = 1796050000;
  in.altitude_m = 100.0f;
  in.has_iaq = true;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  TEST_ASSERT_EQUAL_STRING(
      R"({"schema":1,"seq":1042,"ts":1796050000,"uptime_s":3600,)"
      R"("temperature":22.4,"humidity":41.2,"pressure":1008.3,)"
      R"("pressure_sl":1020.3,"dew_point":8.6,"abs_humidity":8.1,)"
      R"("gas_kohm":152.3,"iaq":48,"static_iaq":52,"iaq_accuracy":3,)"
      R"("co2eq":520,"bvoc":0.6,"gas_pct":71,)"
      R"("ventilate":false,"humidify":false,)"
      R"("valid":{"climate":true,"iaq":true}})",
      o.w.c_str());
}

// Booleans when known, left out when unknown (-1); never null.
void test_env_state_demand_flags() {
  struct Row {
    int8_t vent;
    int8_t humid;
    const char* want;
  };
  const Row rows[] = {
      {1, 0, R"("gas_pct":71,"ventilate":true,"humidify":false,"valid")"},
      {0, 1, R"("gas_pct":71,"ventilate":false,"humidify":true,"valid")"},
      {-1, 1, R"("gas_pct":71,"humidify":true,"valid")"},
      {1, -1, R"("gas_pct":71,"ventilate":true,"valid")"},
      {-1, -1, R"("gas_pct":71,"valid")"},
  };
  for (const Row& row : rows) {
    EnvReading r = full_reading();
    r.ventilate = row.vent;
    r.humidify = row.humid;
    Out o;
    EnvDocInput in;
    in.reading = &r;
    TEST_ASSERT_TRUE(write_env_state(o.w, in));
    const std::string text = o.w.c_str();
    TEST_ASSERT_TRUE_MESSAGE(text.find(row.want) != std::string::npos,
                             text.c_str());
    TEST_ASSERT_TRUE(text.find("null") == std::string::npos);
  }
}

void test_env_state_ts_and_pressure_sl_are_conditional() {
  const EnvReading r = full_reading();
  Out o;
  EnvDocInput in;
  in.reading = &r;
  in.seq = 1;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  TEST_ASSERT_NULL(strstr(o.w.c_str(), "\"ts\""));
  TEST_ASSERT_NULL(strstr(o.w.c_str(), "pressure_sl"));
  TEST_ASSERT_NOT_NULL(strstr(o.w.c_str(), "\"pressure\":1008.3"));
}

void test_env_state_env4_has_only_climate_fields() {
  EnvReading r;
  r.t_c = 20.0f;
  r.rh_pct = 50.0f;
  r.p_pa = 101325.0f;
  r.dew_point_c = 9.26f;
  r.abs_humidity_gm3 = 8.62f;
  r.valid_climate = true;
  r.at_us = 5000000;
  Out o;
  EnvDocInput in;
  in.reading = &r;
  in.seq = 7;
  in.ts = 1700000000;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  TEST_ASSERT_EQUAL_STRING(
      R"({"schema":1,"seq":7,"ts":1700000000,"uptime_s":5,)"
      R"("temperature":20.0,"humidity":50.0,"pressure":1013.3,)"
      R"("dew_point":9.3,"abs_humidity":8.6,)"
      R"("valid":{"climate":true}})",
      o.w.c_str());
}

// The valid object follows the build, not the reading: IAQ builds always
// carry valid.iaq, builds without IAQ never do.
void test_env_state_valid_iaq_follows_the_build() {
  struct Case {
    bool has_iaq;
    bool reading_has_iaq;
    const char* valid;
  };
  const Case cases[] = {
      {true, true, R"("valid":{"climate":true,"iaq":true}})"},
      {true, false, R"("valid":{"climate":true,"iaq":false}})"},
      {false, false, R"("valid":{"climate":true}})"},
      {false, true, R"("valid":{"climate":true}})"},  // stray IAQ data
  };
  for (const Case& c : cases) {
    EnvReading r = full_reading();
    if (!c.reading_has_iaq) {
      r.valid_iaq = false;
      r.iaq_accuracy = 0xFF;
    }
    Out o;
    EnvDocInput in;
    in.reading = &r;
    in.has_iaq = c.has_iaq;
    TEST_ASSERT_TRUE(write_env_state(o.w, in));
    const std::string doc = o.w.c_str();
    TEST_ASSERT_TRUE_MESSAGE(doc.size() >= strlen(c.valid) &&
                                 doc.compare(doc.size() - strlen(c.valid),
                                             strlen(c.valid), c.valid) == 0,
                             doc.c_str());
  }
}

void test_env_state_derived_values_fall_back_to_the_formulas() {
  EnvReading r;
  r.t_c = 20.0f;
  r.rh_pct = 50.0f;
  r.p_pa = 101325.0f;
  r.valid_climate = true;
  Out o;
  EnvDocInput in;
  in.reading = &r;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  TEST_ASSERT_NOT_NULL(strstr(o.w.c_str(), "\"dew_point\":9.3"));
  TEST_ASSERT_NOT_NULL(strstr(o.w.c_str(), "\"abs_humidity\":8.6"));
}

void test_env_state_unavailable_fields_are_omitted_never_nan() {
  EnvReading r;  // everything NaN / 0xFF, nothing valid
  r.at_us = 1000000;
  Out o;
  EnvDocInput in;
  in.reading = &r;
  in.seq = 3;
  in.altitude_m = 10.0f;
  in.has_iaq = true;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  TEST_ASSERT_EQUAL_STRING(
      R"({"schema":1,"seq":3,"uptime_s":1,"valid":{"climate":false,"iaq":false}})",
      o.w.c_str());
}

void test_env_state_climate_fields_need_valid_climate() {
  EnvReading r = full_reading();
  r.valid_climate = false;
  Out o;
  EnvDocInput in;
  in.reading = &r;
  in.altitude_m = 100.0f;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  for (const char* k : {"temperature", "humidity", "\"pressure\"",
                        "pressure_sl", "dew_point", "abs_humidity"}) {
    TEST_ASSERT_NULL_MESSAGE(strstr(o.w.c_str(), k), k);
  }
  TEST_ASSERT_NOT_NULL(strstr(o.w.c_str(), "\"climate\":false"));
}

void test_env_state_estimates_only_once_valid() {
  EnvReading r = full_reading();
  r.valid_iaq = false;
  r.iaq_accuracy = 1;
  Out o;
  EnvDocInput in;
  in.reading = &r;
  in.has_iaq = true;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  for (const char* k : {"\"iaq\":4", "static_iaq", "co2eq", "bvoc", "gas_pct"}) {
    TEST_ASSERT_NULL_MESSAGE(strstr(o.w.c_str(), k), k);
  }
  TEST_ASSERT_NOT_NULL(strstr(o.w.c_str(), "\"iaq_accuracy\":1"));
  TEST_ASSERT_NOT_NULL(strstr(o.w.c_str(), "\"gas_kohm\":152.3"));
  TEST_ASSERT_NOT_NULL(strstr(o.w.c_str(), "\"iaq\":false"));
}

void test_env_state_noise_values_are_omitted_not_printed() {
  EnvReading r = full_reading();
  r.iaq = 1.0e9f;
  r.co2eq_ppm = INFINITY;
  r.static_iaq = -INFINITY;
  Out o;
  EnvDocInput in;
  in.reading = &r;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  TEST_ASSERT_NULL(strstr(o.w.c_str(), "\"iaq\":1"));
  TEST_ASSERT_NULL(strstr(o.w.c_str(), "co2eq"));
  TEST_ASSERT_NULL(strstr(o.w.c_str(), "static_iaq"));
  TEST_ASSERT_NULL(strstr(o.w.c_str(), "inf"));
}

void test_env_state_ts_is_omitted_for_negative_epoch() {
  const EnvReading r = full_reading();
  Out o;
  EnvDocInput in;
  in.reading = &r;
  in.ts = -5;
  TEST_ASSERT_TRUE(write_env_state(o.w, in));
  TEST_ASSERT_NULL(strstr(o.w.c_str(), "\"ts\""));
}

void test_env_state_fits_the_state_budget() {
  EnvReading r = full_reading();
  r.t_c = -40.5f;
  r.p_pa = 110000.0f;
  r.gas_ohm = 9999999.0f;
  r.at_us = 0xFFFFFFFFFFull;
  std::array<char, kMaxStatePayload + 1> big{};
  json::Writer w(big);
  EnvDocInput in;
  in.reading = &r;
  in.seq = 4294967295u;
  in.ts = 4102444800ll;
  in.altitude_m = 5000.0f;
  in.has_iaq = true;
  TEST_ASSERT_TRUE(write_env_state(w, in));
  TEST_ASSERT_TRUE(w.size() <= kMaxStatePayload);
}

void test_env_state_without_reading_fails() {
  Out o;
  EnvDocInput in;
  TEST_ASSERT_FALSE(write_env_state(o.w, in));
}

void test_env_loss_document_matches_the_contract() {
  Out o;
  TEST_ASSERT_TRUE(write_env_loss(o.w, 12, true));
  TEST_ASSERT_EQUAL_STRING(
      R"({"schema":1,"seq":12,"valid":{"climate":false,"iaq":false}})",
      o.w.c_str());
  Out n;
  TEST_ASSERT_TRUE(write_env_loss(n.w, 13, false));
  TEST_ASSERT_EQUAL_STRING(
      R"({"schema":1,"seq":13,"valid":{"climate":false}})", n.w.c_str());
}

void test_sys_state_golden() {
  SysStateView v;
  v.fw = "1.0.0";
  v.ip4 = 0;
  const uint8_t ip[4] = {192, 168, 1, 20};
  uint32_t raw;
  memcpy(&raw, ip, 4);
  v.ip4 = raw;
  v.rssi = -58;
  v.uptime_s = 86400;
  v.heap_free = 182000;
  v.reset = "power_on";
  Out o;
  TEST_ASSERT_TRUE(write_sys_state(o.w, v));
  TEST_ASSERT_EQUAL_STRING(
      R"({"fw":"1.0.0","ip":"192.168.1.20","rssi":-58,"uptime_s":86400,)"
      R"("heap_free":182000,"reset":"power_on"})",
      o.w.c_str());
}

void test_sys_state_omits_unknown_ip_and_rssi() {
  SysStateView v;
  v.fw = "1.0.0";
  Out o;
  TEST_ASSERT_TRUE(write_sys_state(o.w, v));
  TEST_ASSERT_EQUAL_STRING(R"({"fw":"1.0.0","uptime_s":0,"heap_free":0})",
                           o.w.c_str());
}

void test_format_ip4_all_digit_widths() {
  struct Case {
    uint8_t b[4];
    const char* text;
  };
  const Case cases[] = {{{0, 0, 0, 0}, "0.0.0.0"},
                        {{255, 255, 255, 255}, "255.255.255.255"},
                        {{10, 9, 99, 100}, "10.9.99.100"},
                        {{192, 168, 4, 1}, "192.168.4.1"}};
  for (const Case& c : cases) {
    uint32_t raw;
    memcpy(&raw, c.b, 4);
    char out[16];
    const size_t n = format_ip4(raw, out);
    TEST_ASSERT_EQUAL_STRING(c.text, out);
    TEST_ASSERT_EQUAL(strlen(c.text), n);
  }
}

void test_result_documents() {
  Out a;
  TEST_ASSERT_TRUE(write_result(a.w, {17, true, ""}));
  TEST_ASSERT_EQUAL_STRING(R"({"id":17,"ok":true})", a.w.c_str());
  Out b;
  TEST_ASSERT_TRUE(write_result(b.w, {17, false, "range"}));
  TEST_ASSERT_EQUAL_STRING(R"({"id":17,"ok":false,"error":"range"})",
                           b.w.c_str());
  Out c;
  TEST_ASSERT_TRUE(write_result(c.w, {4294967295u, false, "json"}));
  TEST_ASSERT_EQUAL_STRING(R"({"id":4294967295,"ok":false,"error":"json"})",
                           c.w.c_str());
}

void test_error_tokens_cover_every_reason() {
  TEST_ASSERT_EQUAL_STRING("range", std::string(error_token(CmdReason::Range)).c_str());
  TEST_ASSERT_EQUAL_STRING("unsupported",
                           std::string(error_token(CmdReason::Unsupported)).c_str());
  TEST_ASSERT_EQUAL_STRING("invalid", std::string(error_token(CmdReason::Invalid)).c_str());
  TEST_ASSERT_EQUAL_STRING("link", std::string(error_token(CmdReason::Link)).c_str());
  TEST_ASSERT_EQUAL_STRING("timeout", std::string(error_token(CmdReason::Timeout)).c_str());
  TEST_ASSERT_EQUAL_STRING("mismatch", std::string(error_token(CmdReason::Mismatch)).c_str());
  TEST_ASSERT_EQUAL_STRING("invalid", std::string(error_token(CmdReason::None)).c_str());
}

void test_packet_document() {
  HvacPacket p{};
  p.dir = PacketDir::Tx;
  p.len = 4;
  p.data[0] = 0xFC;
  p.data[1] = 0x5A;
  p.data[2] = 0x01;
  p.data[3] = 0x0A;
  p.t_us = 123456000;
  Out o;
  TEST_ASSERT_TRUE(write_packet(o.w, p));
  TEST_ASSERT_EQUAL_STRING(
      R"({"dir":"tx","hex":"fc 5a 01 0a","t":123456})", o.w.c_str());
}

void test_packet_length_is_clamped_to_the_buffer() {
  HvacPacket p{};
  p.dir = PacketDir::Rx;
  p.len = 200;
  for (auto& b : p.data) b = 0xAB;
  Out o;
  TEST_ASSERT_TRUE(write_packet(o.w, p));
  json::Document doc;
  TEST_ASSERT_TRUE(doc.parse(o.w.view()).ok());
  TEST_ASSERT_EQUAL(32 * 3 - 1, doc.root().get("hex").as_string_view()->size());
  p.len = 0;
  Out o2;
  TEST_ASSERT_TRUE(write_packet(o2.w, p));
  TEST_ASSERT_NOT_NULL(strstr(o2.w.c_str(), R"("hex":"")"));
}

}  // namespace

void run_payload_tests() {
  RUN_TEST(test_hvac_state_golden_matches_the_spec_example);
  RUN_TEST(test_hvac_state_unknown_before_any_report_has_no_fields);
  RUN_TEST(test_hvac_state_stale_keeps_last_values);
  RUN_TEST(test_hvac_state_omits_nan_and_formats_half_degrees);
  RUN_TEST(test_hvac_state_every_token_is_lower_case);
  RUN_TEST(test_hvac_state_fits_the_state_budget_in_the_worst_case);
  RUN_TEST(test_hvac_state_overflow_reports_failure);
  RUN_TEST(test_env_state_golden_full_bsec_document);
  RUN_TEST(test_env_state_demand_flags);
  RUN_TEST(test_env_state_ts_and_pressure_sl_are_conditional);
  RUN_TEST(test_env_state_env4_has_only_climate_fields);
  RUN_TEST(test_env_state_valid_iaq_follows_the_build);
  RUN_TEST(test_env_state_derived_values_fall_back_to_the_formulas);
  RUN_TEST(test_env_state_unavailable_fields_are_omitted_never_nan);
  RUN_TEST(test_env_state_climate_fields_need_valid_climate);
  RUN_TEST(test_env_state_estimates_only_once_valid);
  RUN_TEST(test_env_state_noise_values_are_omitted_not_printed);
  RUN_TEST(test_env_state_ts_is_omitted_for_negative_epoch);
  RUN_TEST(test_env_state_fits_the_state_budget);
  RUN_TEST(test_env_state_without_reading_fails);
  RUN_TEST(test_env_loss_document_matches_the_contract);
  RUN_TEST(test_sys_state_golden);
  RUN_TEST(test_sys_state_omits_unknown_ip_and_rssi);
  RUN_TEST(test_format_ip4_all_digit_widths);
  RUN_TEST(test_result_documents);
  RUN_TEST(test_error_tokens_cover_every_reason);
  RUN_TEST(test_packet_document);
  RUN_TEST(test_packet_length_is_clamped_to_the_buffer);
}
