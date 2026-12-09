#include <unity.h>

#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "e4m/tokens.hpp"

using namespace e4m;

void setUp() {}
void tearDown() {}

namespace {

std::string upper(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  return out;
}

// Mixed case: first letter upper, rest lower.
std::string mixed(std::string_view s) {
  std::string out(s);
  for (std::size_t i = 0; i < out.size(); ++i) {
    const auto c = static_cast<unsigned char>(out[i]);
    out[i] = static_cast<char>(i == 0 ? std::toupper(c) : std::tolower(c));
  }
  return out;
}

template <typename E, std::size_t N, typename ToFn, typename ParseFn>
void check_enum_table(ToFn to, ParseFn parse) {
  for (std::size_t i = 0; i < N; ++i) {
    const E v = static_cast<E>(i);
    const std::string_view tok = to(v);
    TEST_ASSERT_FALSE(tok.empty());
    for (char c : tok) {
      const bool lower = c >= 'a' && c <= 'z';
      const bool digit = c >= '0' && c <= '9';
      TEST_ASSERT_TRUE(lower || digit);
    }
    const auto back = parse(tok);
    TEST_ASSERT_TRUE(back.has_value());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(i),
                            static_cast<uint8_t>(*back));
    // Each token must be unique: upper and mixed case resolve to the same value.
    const auto up = parse(upper(tok));
    const auto mx = parse(mixed(tok));
    TEST_ASSERT_TRUE(up.has_value() && mx.has_value());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(*back),
                            static_cast<uint8_t>(*up));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(*back),
                            static_cast<uint8_t>(*mx));
  }
}

}  // namespace

void test_power_round_trip() {
  check_enum_table<Power, 2>(
      [](Power v) { return to_token(v); },
      [](std::string_view s) { return parse_power(s); });
  TEST_ASSERT_EQUAL_STRING("off", std::string(to_token(Power::Off)).c_str());
  TEST_ASSERT_EQUAL_STRING("on", std::string(to_token(Power::On)).c_str());
}

void test_mode_round_trip() {
  check_enum_table<Mode, 5>(
      [](Mode v) { return to_token(v); },
      [](std::string_view s) { return parse_mode(s); });
}

void test_fan_round_trip() {
  check_enum_table<Fan, 6>(
      [](Fan v) { return to_token(v); },
      [](std::string_view s) { return parse_fan(s); });
}

void test_vane_round_trip() {
  check_enum_table<Vane, 7>(
      [](Vane v) { return to_token(v); },
      [](std::string_view s) { return parse_vane(s); });
}

void test_wide_vane_round_trip() {
  check_enum_table<WideVane, 7>(
      [](WideVane v) { return to_token(v); },
      [](std::string_view s) { return parse_wide_vane(s); });
}

void test_output_tokens_match_spec() {
  TEST_ASSERT_EQUAL_STRING("auto", std::string(to_token(Mode::Auto)).c_str());
  TEST_ASSERT_EQUAL_STRING("dry", std::string(to_token(Mode::Dry)).c_str());
  TEST_ASSERT_EQUAL_STRING("quiet", std::string(to_token(Fan::Quiet)).c_str());
  TEST_ASSERT_EQUAL_STRING("1", std::string(to_token(Fan::L1)).c_str());
  TEST_ASSERT_EQUAL_STRING("4", std::string(to_token(Fan::L4)).c_str());
  TEST_ASSERT_EQUAL_STRING("5", std::string(to_token(Vane::P5)).c_str());
  TEST_ASSERT_EQUAL_STRING("swing", std::string(to_token(Vane::Swing)).c_str());
  TEST_ASSERT_EQUAL_STRING("ll", std::string(to_token(WideVane::LL)).c_str());
  TEST_ASSERT_EQUAL_STRING("rr", std::string(to_token(WideVane::RR)).c_str());
  TEST_ASSERT_EQUAL_STRING("split",
                           std::string(to_token(WideVane::Split)).c_str());
}

void test_fan_has_no_five() {
  TEST_ASSERT_FALSE(parse_fan("5").has_value());
  TEST_ASSERT_FALSE(parse_vane("6").has_value());
}

void test_case_insensitive_accepts_all_cases() {
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Power::Off),
                          static_cast<uint8_t>(*parse_power("OFF")));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Power::On),
                          static_cast<uint8_t>(*parse_power("oN")));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::Heat),
                          static_cast<uint8_t>(*parse_mode("HeAt")));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Fan::Quiet),
                          static_cast<uint8_t>(*parse_fan("QUIET")));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Vane::Swing),
                          static_cast<uint8_t>(*parse_vane("SWING")));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WideVane::Split),
                          static_cast<uint8_t>(*parse_wide_vane("sPlIt")));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(WideVane::LL),
                          static_cast<uint8_t>(*parse_wide_vane("LL")));
}

void test_hostile_strings_rejected() {
  const std::string_view hostile[] = {
      "",          " ",        " on",     "on ",      "\ton",    "on\n",
      "o",         "onn",      "of",      "offf",     "+1",      "01",
      "1 ",        "one",      "autoo",   "-",        "null",    "true",
      "\xC3\xA9",  "\xEF\xBC\xAF\xEF\xBC\xAE",  // fullwidth "ON"
      "ON\x80",    "\xFF",     "off\x7f", "heat\r",
  };
  for (std::string_view s : hostile) {
    TEST_ASSERT_FALSE(parse_power(s).has_value());
    TEST_ASSERT_FALSE(parse_mode(s).has_value());
    TEST_ASSERT_FALSE(parse_fan(s).has_value());
    TEST_ASSERT_FALSE(parse_vane(s).has_value());
    TEST_ASSERT_FALSE(parse_wide_vane(s).has_value());
  }
}

void test_embedded_nul_rejected() {
  // The view length must cover the NUL, or the test proves nothing.
  const std::string_view nul_on("on\0", 3);
  const std::string_view nul_only("\0", 1);
  TEST_ASSERT_EQUAL_UINT(3, nul_on.size());
  TEST_ASSERT_FALSE(parse_power(nul_on).has_value());
  TEST_ASSERT_FALSE(parse_power(nul_only).has_value());
  TEST_ASSERT_FALSE(parse_fan(std::string_view("1\0", 2)).has_value());
}

void test_partial_and_cross_type_rejected() {
  TEST_ASSERT_FALSE(parse_mode("cool2").has_value());
  TEST_ASSERT_FALSE(parse_mode("on").has_value());
  TEST_ASSERT_FALSE(parse_power("auto").has_value());
  TEST_ASSERT_FALSE(parse_wide_vane("swing ").has_value());
  TEST_ASSERT_FALSE(parse_wide_vane("l l").has_value());
  TEST_ASSERT_FALSE(parse_vane("<<").has_value());
}

void test_out_of_range_enum_has_no_token() {
  TEST_ASSERT_TRUE(to_token(static_cast<Power>(7)).empty());
  TEST_ASSERT_TRUE(to_token(static_cast<Mode>(200)).empty());
  TEST_ASSERT_TRUE(to_token(static_cast<Fan>(6)).empty());
  TEST_ASSERT_TRUE(to_token(static_cast<Vane>(7)).empty());
  TEST_ASSERT_TRUE(to_token(static_cast<WideVane>(9)).empty());
}

void test_humidity_gate_tokens() {
  const struct { RhGate g; const char* tok; } rows[] = {
      {RhGate::Unknown, "unknown"}, {RhGate::Active, "active"},
      {RhGate::NoSource, "no_source"}, {RhGate::NoValue, "no_value"},
      {RhGate::Warm, "warm"}, {RhGate::Summer, "summer"},
      {RhGate::NoClock, "no_clock"}};
  for (const auto& row : rows) {
    TEST_ASSERT_EQUAL_STRING(row.tok, std::string(to_token(row.g)).c_str());
  }
  TEST_ASSERT_TRUE(to_token(static_cast<RhGate>(7)).empty());
}

void test_outdoor_source_tokens() {
  TEST_ASSERT_EQUAL_STRING("none", std::string(to_token(OutdoorSource::None)).c_str());
  TEST_ASSERT_EQUAL_STRING("mqtt", std::string(to_token(OutdoorSource::Mqtt)).c_str());
  TEST_ASSERT_EQUAL_STRING("rest", std::string(to_token(OutdoorSource::Rest)).c_str());
  TEST_ASSERT_TRUE(to_token(static_cast<OutdoorSource>(3)).empty());
  for (OutdoorSource s : {OutdoorSource::None, OutdoorSource::Mqtt,
                          OutdoorSource::Rest}) {
    TEST_ASSERT_TRUE(parse_outdoor_source(to_token(s)) == s);
  }
  TEST_ASSERT_TRUE(parse_outdoor_source("REST") == OutdoorSource::Rest);
  for (const char* bad : {"", "re", "rest ", "http", "0"}) {
    TEST_ASSERT_FALSE(parse_outdoor_source(std::string_view(bad)).has_value());
  }
  TEST_ASSERT_FALSE(
      parse_outdoor_source(std::string_view("none\0x", 6)).has_value());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_power_round_trip);
  RUN_TEST(test_mode_round_trip);
  RUN_TEST(test_fan_round_trip);
  RUN_TEST(test_vane_round_trip);
  RUN_TEST(test_wide_vane_round_trip);
  RUN_TEST(test_output_tokens_match_spec);
  RUN_TEST(test_fan_has_no_five);
  RUN_TEST(test_case_insensitive_accepts_all_cases);
  RUN_TEST(test_hostile_strings_rejected);
  RUN_TEST(test_embedded_nul_rejected);
  RUN_TEST(test_partial_and_cross_type_rejected);
  RUN_TEST(test_out_of_range_enum_has_no_token);
  RUN_TEST(test_humidity_gate_tokens);
  RUN_TEST(test_outdoor_source_tokens);
  return UNITY_END();
}
