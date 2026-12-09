#include <unity.h>

#include <cmath>
#include <string>

#include "e4m/outdoor/temperature.hpp"

using namespace e4m::outdoor;

void run_poll_tests();
void run_lifecycle_tests();

void setUp() {}
void tearDown() {}

namespace {

void expect_ok(const char* payload, const char* path, bool f, float want_c) {
  const Parse p = parse_temperature(payload, path, f);
  TEST_ASSERT_EQUAL_MESSAGE(static_cast<int>(ParseError::None),
                            static_cast<int>(p.error), payload);
  TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.001f, want_c, p.value_c, payload);
}

void expect_err(const std::string& payload, const char* path, bool f,
                ParseError want) {
  const Parse p = parse_temperature(payload, path, f);
  TEST_ASSERT_EQUAL_MESSAGE(static_cast<int>(want), static_cast<int>(p.error),
                            payload.substr(0, 40).c_str());
}

void test_json_member_in_celsius() {
  expect_ok("{\"temperature\":3.2}", ".temperature", false, 3.2f);
  expect_ok("{\"temperature\":-4.5,\"humidity\":80}", ".temperature", false,
            -4.5f);
  expect_ok("{\"current\":{\"temperature_2m\":7}}", ".current.temperature_2m",
            false, 7.0f);
  expect_ok("{\"a\":[{\"t\":1.5},{\"t\":2.5}]}", ".a[1].t", false, 2.5f);
}

void test_fahrenheit_is_converted() {
  expect_ok("{\"temperature\":32}", ".temperature", true, 0.0f);
  expect_ok("{\"temperature\":50}", ".temperature", true, 10.0f);
  expect_ok("{\"temperature\":-4}", ".temperature", true, -20.0f);
  expect_ok("{\"temperature\":86}", ".temperature", true, 30.0f);
}

void test_empty_path_takes_a_bare_number() {
  expect_ok("3.2", "", false, 3.2f);
  expect_ok("  -4.5\r\n", "", false, -4.5f);
  expect_ok("41", "", true, 5.0f);
  expect_err("{\"temperature\":3}", "", false, ParseError::NotNumber);
  expect_err("[3]", "", false, ParseError::NotNumber);
}

void test_range_edges_in_celsius() {
  expect_ok("60", "", false, 60.0f);
  expect_ok("-50", "", false, -50.0f);
  expect_err("60.1", "", false, ParseError::Range);
  expect_err("-50.1", "", false, ParseError::Range);
}

void test_range_edges_in_fahrenheit() {
  expect_ok("140", "", true, 60.0f);
  expect_ok("-58", "", true, -50.0f);
  expect_err("140.2", "", true, ParseError::Range);
  expect_err("-58.2", "", true, ParseError::Range);
}

void test_the_value_must_be_a_number() {
  expect_err("{\"t\":\"3.2\"}", ".t", false, ParseError::NotNumber);
  expect_err("{\"t\":null}", ".t", false, ParseError::NotNumber);
  expect_err("{\"t\":true}", ".t", false, ParseError::NotNumber);
  expect_err("{\"t\":[1]}", ".t", false, ParseError::NotNumber);
  expect_err("{\"t\":{}}", ".t", false, ParseError::NotNumber);
  expect_err("{\"t\":1e999}", ".t", false, ParseError::NotNumber);
}

void test_missing_members_and_bad_paths() {
  expect_err("{\"x\":1}", ".t", false, ParseError::Missing);
  expect_err("{\"t\":1}", ".t.u", false, ParseError::Missing);
  expect_err("{\"t\":[1]}", ".t[1]", false, ParseError::Missing);
  expect_err("{\"t\":1}", ".t[", false, ParseError::Missing);
  expect_err("{\"t\":1}", "..t", false, ParseError::Missing);
}

void test_broken_json() {
  expect_err("", ".t", false, ParseError::Json);
  expect_err("{", ".t", false, ParseError::Json);
  expect_err("{\"t\":1,}", ".t", false, ParseError::Json);
  expect_err("{\"t\":1}{}", ".t", false, ParseError::Json);
  expect_err("{\"t\":1,\"t\":2}", ".t", false, ParseError::Json);
  expect_err("nan", "", false, ParseError::Json);
  expect_err("<html>", "", false, ParseError::Json);
}

void test_size_limit() {
  std::string padded = "{\"t\":1}";
  padded.append(kMaxPayload - padded.size(), ' ');
  expect_ok(padded.c_str(), ".t", false, 1.0f);
  expect_err(padded + " ", ".t", false, ParseError::TooLarge);
  expect_err(std::string(100000, 'x'), ".t", false, ParseError::TooLarge);
}

void test_too_many_tokens_is_a_json_error() {
  std::string many = "{\"t\":1,\"pad\":[";
  for (int i = 0; i < 200; ++i) many += i ? ",0" : "0";
  many += "]}";
  expect_err(many, ".t", false, ParseError::Json);
}

void test_error_text_is_stable() {
  TEST_ASSERT_EQUAL_STRING("ok", error_text(ParseError::None));
  TEST_ASSERT_EQUAL_STRING("too large", error_text(ParseError::TooLarge));
  TEST_ASSERT_EQUAL_STRING("not json", error_text(ParseError::Json));
  TEST_ASSERT_EQUAL_STRING("no such value", error_text(ParseError::Missing));
  TEST_ASSERT_EQUAL_STRING("not a number", error_text(ParseError::NotNumber));
  TEST_ASSERT_EQUAL_STRING("out of range", error_text(ParseError::Range));
}

}  // namespace

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_json_member_in_celsius);
  RUN_TEST(test_fahrenheit_is_converted);
  RUN_TEST(test_empty_path_takes_a_bare_number);
  RUN_TEST(test_range_edges_in_celsius);
  RUN_TEST(test_range_edges_in_fahrenheit);
  RUN_TEST(test_the_value_must_be_a_number);
  RUN_TEST(test_missing_members_and_bad_paths);
  RUN_TEST(test_broken_json);
  RUN_TEST(test_size_limit);
  RUN_TEST(test_too_many_tokens_is_a_json_error);
  RUN_TEST(test_error_text_is_stable);
  run_poll_tests();
  run_lifecycle_tests();
  return UNITY_END();
}
