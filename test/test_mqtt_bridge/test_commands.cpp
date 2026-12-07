#include <unity.h>

#include <cmath>
#include <initializer_list>
#include <string>
#include <string_view>

#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/product_commands.hpp"
#include "e4m/tokens.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using namespace std::literals;

namespace {

HvacSetParse parse(std::string_view s) { return parse_hvac_set(s); }

void expect_error(std::string_view payload, CmdParseError e) {
  const std::string msg(payload.substr(0, 60));
  const HvacSetParse r = parse(payload);
  TEST_ASSERT_EQUAL_MESSAGE(e, r.error, msg.c_str());
  TEST_ASSERT_TRUE_MESSAGE(r.patch.empty(), msg.c_str());
}

void test_valid_full_patch() {
  const auto r = parse(
      R"({"power":"on","mode":"heat","setpoint":21,"fan":"quiet","vane":"swing","wide_vane":"split"})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_EQUAL(Power::On, *r.patch.power);
  TEST_ASSERT_EQUAL(Mode::Heat, *r.patch.mode);
  TEST_ASSERT_EQUAL_FLOAT(21.0f, *r.patch.setpoint_c);
  TEST_ASSERT_EQUAL(Fan::Quiet, *r.patch.fan);
  TEST_ASSERT_EQUAL(Vane::Swing, *r.patch.vane);
  TEST_ASSERT_EQUAL(WideVane::Split, *r.patch.wide_vane);
}

void test_partial_patches_set_only_given_fields() {
  auto r = parse(R"({"fan":"2"})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_TRUE(r.patch.fan.has_value());
  TEST_ASSERT_FALSE(r.patch.power.has_value());
  TEST_ASSERT_FALSE(r.patch.mode.has_value());
  TEST_ASSERT_FALSE(r.patch.setpoint_c.has_value());
  TEST_ASSERT_FALSE(r.patch.vane.has_value());
  TEST_ASSERT_FALSE(r.patch.wide_vane.has_value());

  r = parse(R"({"setpoint":22.5})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_EQUAL_FLOAT(22.5f, *r.patch.setpoint_c);
  TEST_ASSERT_FALSE(r.patch.fan.has_value());
}

void test_every_token_both_ways() {
  for (int i = 0; i <= static_cast<int>(Power::On); ++i) {
    const auto v = static_cast<Power>(i);
    const std::string p = R"({"power":")" + std::string(to_token(v)) + R"("})";
    TEST_ASSERT_EQUAL(v, *parse(p).patch.power);
  }
  for (int i = 0; i <= static_cast<int>(Mode::Heat); ++i) {
    const auto v = static_cast<Mode>(i);
    const std::string p = R"({"mode":")" + std::string(to_token(v)) + R"("})";
    TEST_ASSERT_EQUAL(v, *parse(p).patch.mode);
  }
  for (int i = 0; i <= static_cast<int>(Fan::L4); ++i) {
    const auto v = static_cast<Fan>(i);
    const std::string p = R"({"fan":")" + std::string(to_token(v)) + R"("})";
    TEST_ASSERT_EQUAL(v, *parse(p).patch.fan);
  }
  for (int i = 0; i <= static_cast<int>(Vane::Swing); ++i) {
    const auto v = static_cast<Vane>(i);
    const std::string p = R"({"vane":")" + std::string(to_token(v)) + R"("})";
    TEST_ASSERT_EQUAL(v, *parse(p).patch.vane);
  }
  for (int i = 0; i <= static_cast<int>(WideVane::Swing); ++i) {
    const auto v = static_cast<WideVane>(i);
    const std::string p =
        R"({"wide_vane":")" + std::string(to_token(v)) + R"("})";
    TEST_ASSERT_EQUAL(v, *parse(p).patch.wide_vane);
  }
}

void test_tokens_are_case_insensitive_and_escapes_decode() {
  auto r = parse(R"({"power":"ON","mode":"CoOl","fan":"QUIET","vane":"SWING","wide_vane":"RR"})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_EQUAL(Power::On, *r.patch.power);
  TEST_ASSERT_EQUAL(Mode::Cool, *r.patch.mode);
  TEST_ASSERT_EQUAL(Fan::Quiet, *r.patch.fan);
  TEST_ASSERT_EQUAL(Vane::Swing, *r.patch.vane);
  TEST_ASSERT_EQUAL(WideVane::RR, *r.patch.wide_vane);
  r = parse(R"({"mode":"cool"})");
  TEST_ASSERT_EQUAL(Mode::Cool, *r.patch.mode);
}

void test_setpoint_number_forms() {
  struct Case {
    const char* json;
    float value;
  };
  const Case ok[] = {{R"({"setpoint":22})", 22.0f},
                     {R"({"setpoint":22.0})", 22.0f},
                     {R"({"setpoint":2.2e1})", 22.0f},
                     {R"({"setpoint":22.5})", 22.5f},
                     {R"({"setpoint":0})", 0.0f},
                     {R"({"setpoint":-3.5})", -3.5f},
                     {R"({"setpoint":99})", 99.0f},  // range is hvac's job
                     {R"({ "setpoint" : 21 })", 21.0f}};
  for (const Case& c : ok) {
    const auto r = parse(c.json);
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::None, r.error, c.json);
    TEST_ASSERT_EQUAL_FLOAT(c.value, *r.patch.setpoint_c);
  }
}

void test_unknown_keys_are_ignored() {
  const auto r = parse(
      R"({"power":"on","foo":1,"bar":{"x":[1,2,{"y":null}]},"Power":"off","isee":true})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_EQUAL(Power::On, *r.patch.power);
  TEST_ASSERT_FALSE(r.patch.mode.has_value());
}

void test_wrong_types_reject_the_whole_message() {
  const char* bad[] = {
      R"({"power":1})",           R"({"power":true})",
      R"({"power":null})",        R"({"power":{}})",
      R"({"power":["on"]})",      R"({"mode":0})",
      R"({"mode":false})",        R"({"fan":2})",
      R"({"fan":null})",          R"({"vane":1})",
      R"({"vane":[]})",           R"({"wide_vane":3})",
      R"({"setpoint":"22"})",     R"({"setpoint":true})",
      R"({"setpoint":null})",     R"({"setpoint":[22]})",
      R"({"setpoint":{"v":22}})", R"({"setpoint":"22.5"})",
      R"({"setpoint":""})",
  };
  for (const char* b : bad) expect_error(b, CmdParseError::Invalid);
}

void test_invalid_tokens_reject_the_whole_message() {
  const char* bad[] = {
      R"({"power":"maybe"})",     R"({"power":""})",
      R"({"power":" on"})",       R"({"power":"on "})",
      R"({"mode":"heat2"})",      R"({"mode":"fan_only"})",
      R"({"fan":"5"})",           R"({"fan":"0"})",
      R"({"fan":"3.0"})",         R"({"vane":"6"})",
      R"({"vane":"0"})",          R"({"wide_vane":"x"})",
      R"({"wide_vane":"<<"})",    R"({"wide_vane":"|"})",
      R"({"power":"\u0000"})",    R"({"power":"o\u0000n"})",
      R"({"mode":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})",
  };
  for (const char* b : bad) expect_error(b, CmdParseError::Invalid);
}

void test_one_bad_field_rejects_valid_siblings() {
  expect_error(R"({"power":"on","fan":"9"})", CmdParseError::Invalid);
  expect_error(R"({"power":"on","mode":"cool","setpoint":"hot"})",
               CmdParseError::Invalid);
  expect_error(R"({"setpoint":21,"wide_vane":5})", CmdParseError::Invalid);
}

void test_nonfinite_and_out_of_float_range_numbers() {
  expect_error(R"({"setpoint":1e999})", CmdParseError::Invalid);
  expect_error(R"({"setpoint":-1e999})", CmdParseError::Invalid);
  expect_error(R"({"setpoint":1e39})", CmdParseError::Invalid);
  expect_error(R"({"setpoint":-1e39})", CmdParseError::Invalid);
  expect_error(R"({"setpoint":"NaN"})", CmdParseError::Invalid);
  expect_error(R"({"setpoint":"inf"})", CmdParseError::Invalid);
  expect_error(R"({"setpoint":"Infinity"})", CmdParseError::Invalid);
  // Bare NaN/Infinity are not JSON at all.
  expect_error(R"({"setpoint":NaN})", CmdParseError::Json);
  expect_error(R"({"setpoint":Infinity})", CmdParseError::Json);
  expect_error(R"({"setpoint":-Infinity})", CmdParseError::Json);
  expect_error(R"({"setpoint":nan})", CmdParseError::Json);
}

void test_non_object_roots_are_invalid() {
  const char* bad[] = {"[]", "1", "22.5", "\"on\"", "null", "true",
                       R"([{"power":"on"}])"};
  for (const char* b : bad) expect_error(b, CmdParseError::Invalid);
}

void test_nothing_recognised_is_invalid() {
  expect_error("{}", CmdParseError::Invalid);
  expect_error(R"({"foo":1})", CmdParseError::Invalid);
  expect_error(R"({"reboot":true})", CmdParseError::Invalid);
  expect_error(R"({"POWER":"on"})", CmdParseError::Invalid);  // keys: exact
}

void test_malformed_json() {
  const std::string_view bad[] = {
      ""sv,
      "   "sv,
      "{"sv,
      "}"sv,
      R"({"power":"on")"sv,
      R"({"power":"on",})"sv,
      R"({"power":"on"} x)"sv,
      R"({'power':'on'})"sv,
      R"({power:"on"})"sv,
      R"({"power":"on" "mode":"cool"})"sv,
      R"({"setpoint":01})"sv,
      R"({"setpoint":.5})"sv,
      R"({"setpoint":22.})"sv,
      R"({"setpoint":+22})"sv,
      R"({"setpoint":0x16})"sv,
      R"({"setpoint":1e})"sv,
      "\xEF\xBB\xBF{\"power\":\"on\"}"sv,
      "{\"power\":\"o\nn\"}"sv,
      R"({"power":"o\qn"})"sv,
      R"({"power":"\ud800"})"sv,
      R"({"power":"\u00zz"})"sv,
      "{\"power\":\"\xC3\x28\"}"sv,
      R"({/*c*/"power":"on"})"sv,
      "{\"power\":\"on\"}\0"sv,
  };
  for (std::string_view b : bad) expect_error(b, CmdParseError::Json);
}

void test_duplicate_keys_are_a_json_error() {
  expect_error(R"({"power":"on","power":"off"})", CmdParseError::Json);
  expect_error(R"({"fan":"1","fan":"1"})", CmdParseError::Json);
  expect_error(R"({"power":"on","power":"off"})", CmdParseError::Json);
  expect_error(R"({"x":1,"x":2,"power":"on"})", CmdParseError::Json);
}

void test_nested_garbage_is_bounded() {
  // Deep nesting beyond the parse limit is a json error, never recursion.
  std::string deep = R"({"power":"on","x":)";
  for (int i = 0; i < 200; ++i) deep += "[";
  for (int i = 0; i < 200; ++i) deep += "]";
  deep += "}";
  expect_error(deep, CmdParseError::Json);
  // Wide garbage runs into the token limit.
  std::string wide = R"({"power":"on")";
  for (int i = 0; i < 40; ++i) wide += ",\"k" + std::to_string(i) + "\":1";
  wide += "}";
  expect_error(wide, CmdParseError::Json);
  // Shallow nested unknown data is simply ignored.
  const auto r = parse(R"({"power":"on","x":{"y":{"z":[1]}}})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
}

void test_parse_is_memory_safe_on_exact_sized_input() {
  // ASan sees any read past the end when the view is not NUL-terminated.
  const std::string s = R"({"mode":"cool","setpoint":23.5})";
  for (size_t n = 0; n <= s.size(); ++n) {
    char* heap = new char[n == 0 ? 1 : n];
    for (size_t i = 0; i < n; ++i) heap[i] = s[i];
    (void)parse(std::string_view(heap, n));
    (void)parse_remote_temp(std::string_view(heap, n));
    (void)parse_sys_set(std::string_view(heap, n));
    delete[] heap;
  }
}

RemoteTempParse rt(std::string_view s) { return parse_remote_temp(s); }

void test_remote_temp_accepts_number_or_object() {
  struct Case {
    const char* json;
    float v;
  };
  const Case ok[] = {{"21.5", 21.5f},          {"21", 21.0f},
                     {" 21.5 ", 21.5f},        {"10", 10.0f},
                     {"41", 41.0f},            {"41.0", 41.0f},
                     {"1e1", 10.0f},           {R"({"temp":10})", 10.0f},
                     {R"({"temp":41})", 41.0f},
                     {R"({"temp":21.5})", 21.5f},
                     {R"({"temp":19,"x":1})", 19.0f}};
  for (const Case& c : ok) {
    const auto r = rt(c.json);
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::None, r.error, c.json);
    TEST_ASSERT_FALSE_MESSAGE(r.clear, c.json);
    TEST_ASSERT_EQUAL_FLOAT(c.v, r.value_c);
  }
}

void test_remote_temp_clear_forms() {
  for (const std::string_view s :
       {""sv, "null"sv, "  "sv, "\n"sv, R"({"temp":null})"sv}) {
    const auto r = rt(s);
    TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
    TEST_ASSERT_TRUE(r.clear);
  }
}

void test_remote_temp_rejects_garbage() {
  const std::string_view invalid[] = {
      R"("21.5")"sv,        "true"sv,           "[]"sv,
      "[21.5]"sv,           "{}"sv,             R"({"temp":"21"})"sv,
      R"({"t":21})"sv,      R"({"temp":true})"sv, R"({"temp":[1]})"sv,
      "1e999"sv,            "-1e999"sv,         "1e39"sv,
  };
  for (std::string_view s : invalid) {
    const auto r = rt(s);
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::Invalid, r.error,
                              std::string(s).c_str());
    TEST_ASSERT_FALSE(r.clear);
  }
  const std::string_view json_err[] = {
      "NaN"sv, "Infinity"sv, "21.5abc"sv, "21,5"sv, ".5"sv, "+1"sv,
      R"({"temp":1,"temp":2})"sv, "{"sv, "nul"sv, "nulll"sv, "0x10"sv,
  };
  for (std::string_view s : json_err) {
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::Json, rt(s).error,
                              std::string(s).c_str());
  }
}

// Same limits as REST: outside 10..41 C is refused, never clamped.
void test_remote_temp_out_of_range_is_not_clamped() {
  const std::string_view bad[] = {
      "9.9"sv,   "41.1"sv,  "-127"sv, "0"sv,    "-5"sv,   "1000"sv,
      "1e38"sv,  "-1e38"sv, "9.999"sv, "41.001"sv,
      R"({"temp":9.9})"sv,  R"({"temp":41.1})"sv,
      R"({"temp":-127})"sv, R"({"temp":1000})"sv,
  };
  for (std::string_view s : bad) {
    const auto r = rt(s);
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::Range, r.error,
                              std::string(s).c_str());
    TEST_ASSERT_FALSE(r.clear);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, r.value_c);
  }
}

SysSetParse sys(std::string_view s) { return parse_sys_set(s); }

void test_sys_set_reboot_requires_literal_true() {
  auto r = sys(R"({"reboot":true})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_TRUE(r.reboot);
  r = sys(R"({"reboot":false})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_FALSE(r.reboot);
  for (const char* b : {R"({"reboot":1})", R"({"reboot":"true"})",
                        R"({"reboot":null})", R"({"reboot":[]})",
                        R"({"reboot":{}})", R"({"reboot":0})"}) {
    r = sys(b);
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::Invalid, r.error, b);
    TEST_ASSERT_FALSE_MESSAGE(r.reboot, b);
  }
}

void test_sys_set_debug_toggles() {
  auto r = sys(R"({"debug":{"mqtt_log":true,"packets":false}})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_TRUE(*r.mqtt_log);
  TEST_ASSERT_FALSE(*r.packets);
  TEST_ASSERT_FALSE(r.reboot);
  r = sys(R"({"debug":{"packets":true}})");
  TEST_ASSERT_FALSE(r.mqtt_log.has_value());
  TEST_ASSERT_TRUE(*r.packets);
  r = sys(R"({"reboot":true,"debug":{"mqtt_log":true},"x":1})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_TRUE(r.reboot);
  TEST_ASSERT_TRUE(*r.mqtt_log);
  r = sys(R"({"debug":{}})");
  TEST_ASSERT_EQUAL(CmdParseError::None, r.error);
  TEST_ASSERT_FALSE(r.mqtt_log.has_value());
}

void test_sys_set_one_bad_part_rejects_all_including_reboot() {
  for (const char* b : {R"({"reboot":true,"debug":{"packets":1}})",
                        R"({"reboot":true,"debug":true})",
                        R"({"reboot":true,"debug":"on"})",
                        R"({"debug":{"mqtt_log":"yes"}})",
                        R"({"debug":{"mqtt_log":null}})",
                        R"({"debug":[]})", R"({"debug":1})"}) {
    const auto r = sys(b);
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::Invalid, r.error, b);
    TEST_ASSERT_FALSE_MESSAGE(r.reboot, b);
    TEST_ASSERT_FALSE_MESSAGE(r.mqtt_log.has_value(), b);
    TEST_ASSERT_FALSE_MESSAGE(r.packets.has_value(), b);
  }
}

void test_sys_set_non_object_and_malformed() {
  for (const char* b : {"{}", R"({"x":1})", "[]", "true", "1", "null",
                        R"("reboot")"}) {
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::Invalid, sys(b).error, b);
  }
  for (const std::string_view b :
       {""sv, "{"sv, R"({"reboot":true,"reboot":true})"sv, "reboot"sv,
        R"({"reboot":true)"sv, R"({"reboot":TRUE})"sv}) {
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::Json, sys(b).error,
                              std::string(b).c_str());
    TEST_ASSERT_FALSE(sys(b).reboot);
  }
}

}  // namespace

void run_command_tests() {
  RUN_TEST(test_valid_full_patch);
  RUN_TEST(test_partial_patches_set_only_given_fields);
  RUN_TEST(test_every_token_both_ways);
  RUN_TEST(test_tokens_are_case_insensitive_and_escapes_decode);
  RUN_TEST(test_setpoint_number_forms);
  RUN_TEST(test_unknown_keys_are_ignored);
  RUN_TEST(test_wrong_types_reject_the_whole_message);
  RUN_TEST(test_invalid_tokens_reject_the_whole_message);
  RUN_TEST(test_one_bad_field_rejects_valid_siblings);
  RUN_TEST(test_nonfinite_and_out_of_float_range_numbers);
  RUN_TEST(test_non_object_roots_are_invalid);
  RUN_TEST(test_nothing_recognised_is_invalid);
  RUN_TEST(test_malformed_json);
  RUN_TEST(test_duplicate_keys_are_a_json_error);
  RUN_TEST(test_nested_garbage_is_bounded);
  RUN_TEST(test_parse_is_memory_safe_on_exact_sized_input);
  RUN_TEST(test_remote_temp_accepts_number_or_object);
  RUN_TEST(test_remote_temp_clear_forms);
  RUN_TEST(test_remote_temp_rejects_garbage);
  RUN_TEST(test_remote_temp_out_of_range_is_not_clamped);
  RUN_TEST(test_sys_set_reboot_requires_literal_true);
  RUN_TEST(test_sys_set_debug_toggles);
  RUN_TEST(test_sys_set_one_bad_part_rejects_all_including_reboot);
  RUN_TEST(test_sys_set_non_object_and_malformed);
}
