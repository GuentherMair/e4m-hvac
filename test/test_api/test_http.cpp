#include <unity.h>

#include <string>

#include "api_suites.hpp"
#include "e4m/api/http.hpp"

using namespace e4m::api;

namespace {

void test_x_e4m_only_exactly_one() {
  TEST_ASSERT_TRUE(header_is_one("1"));
  TEST_ASSERT_TRUE(header_is_one(" 1"));
  TEST_ASSERT_TRUE(header_is_one("1 \t"));
  const char* bad[] = {"",   "0",  "11", "1,1", "01", "true", "1 1",
                       "+1", "-1", "1\n", "\n1", "x1", "1x",   "１"};
  for (const char* b : bad) {
    TEST_ASSERT_FALSE_MESSAGE(header_is_one(b), b);
  }
}

void test_json_content_type() {
  TEST_ASSERT_TRUE(is_json_content_type("application/json"));
  TEST_ASSERT_TRUE(is_json_content_type("Application/JSON"));
  TEST_ASSERT_TRUE(is_json_content_type("application/json; charset=utf-8"));
  TEST_ASSERT_TRUE(is_json_content_type(" application/json ;charset=utf-8"));
  const char* bad[] = {"",
                       "text/plain",
                       "application/jsonx",
                       "application/json-patch+json",
                       "application/x-www-form-urlencoded",
                       "multipart/form-data; boundary=x",
                       "application/octet-stream",
                       "xapplication/json",
                       "application/json,text/plain",
                       ";application/json",
                       "application/ json"};
  for (const char* b : bad) {
    TEST_ASSERT_FALSE_MESSAGE(is_json_content_type(b), b);
  }
}

void test_octet_content_type() {
  TEST_ASSERT_TRUE(is_octet_content_type("application/octet-stream"));
  TEST_ASSERT_TRUE(is_octet_content_type("Application/Octet-Stream"));
  TEST_ASSERT_FALSE(is_octet_content_type("application/json"));
  TEST_ASSERT_FALSE(is_octet_content_type("application/octet-streams"));
  TEST_ASSERT_FALSE(is_octet_content_type(""));
}

struct LenCase {
  const char* in;
  Length state;
  uint64_t value;
};

void test_content_length_table() {
  const LenCase cases[] = {
      {"", Length::Absent, 0},
      {"0", Length::Valid, 0},
      {"4096", Length::Valid, 4096},
      {"4097", Length::Valid, 4097},
      {"007", Length::Valid, 7},
      {"18446744073709551615", Length::Valid, UINT64_MAX},
      {"18446744073709551616", Length::Valid, UINT64_MAX},
      {"99999999999999999999999999", Length::Valid, UINT64_MAX},
      {" 5", Length::Invalid, 0},
      {"5 ", Length::Invalid, 0},
      {"-1", Length::Invalid, 0},
      {"+1", Length::Invalid, 0},
      {"1,2", Length::Invalid, 0},
      {"0x10", Length::Invalid, 0},
      {"1e3", Length::Invalid, 0},
      {"12a", Length::Invalid, 0},
      {"1.0", Length::Invalid, 0},
  };
  for (const LenCase& c : cases) {
    const ParsedLength p = parse_content_length(c.in);
    TEST_ASSERT_EQUAL_INT_MESSAGE(int(c.state), int(p.state), c.in);
    if (c.state == Length::Valid) {
      TEST_ASSERT_TRUE_MESSAGE(c.value == p.value, c.in);
    }
  }
}

void test_path_clean_table() {
  const char* good[] = {"/", "/api/state", "/assets/app.js",
                        "/assets/a/b/c.css", "/a-b_c.d~e", "/api/config/net"};
  for (const char* g : good) TEST_ASSERT_TRUE_MESSAGE(path_is_clean(g), g);
  const std::string long_path = "/" + std::string(kMaxPathLen, 'a');
  const std::string max_path = "/" + std::string(kMaxPathLen - 1, 'a');
  TEST_ASSERT_TRUE(path_is_clean(max_path));
  TEST_ASSERT_FALSE(path_is_clean(long_path));
  const std::string bad[] = {
      "",         "api",        "/../etc/passwd", "/a/../b",   "/a/./b",
      "/..",      "/.",         "//",             "/a//b",     "/a%2e%2e/b",
      "/%2e%2e/", "/a\\b",      "/a b",           "/a\tb",     "/a\nb",
      std::string("/a\0b", 4),  "/a?b",           "/a#b",      "/caf\xc3\xa9",
      "/\x7f",    "/a\x01"};
  for (const std::string& b : bad) {
    TEST_ASSERT_FALSE_MESSAGE(path_is_clean(b), b.c_str());
  }
}

void test_api_path_prefix() {
  TEST_ASSERT_TRUE(is_api_path("/api"));
  TEST_ASSERT_TRUE(is_api_path("/api/"));
  TEST_ASSERT_TRUE(is_api_path("/api/state"));
  TEST_ASSERT_FALSE(is_api_path("/apix"));
  TEST_ASSERT_FALSE(is_api_path("/API/state"));
  TEST_ASSERT_FALSE(is_api_path("/"));
  TEST_ASSERT_FALSE(is_api_path("/assets/api/x"));
}

void test_error_table_is_closed_and_consistent() {
  // Every code is unique, lower case, and has a status of the documented
  // set.
  for (size_t i = 0; i < kErrCount; ++i) {
    const ErrInfo a = info(kAllErrors[i]);
    TEST_ASSERT_FALSE(a.code.empty());
    for (char c : a.code) {
      TEST_ASSERT_TRUE((c >= 'a' && c <= 'z') || c == '_');
    }
    const uint16_t ok[] = {400, 401, 403, 404, 405, 409, 413, 429, 500, 503};
    bool known = false;
    for (uint16_t s : ok) known |= s == a.status;
    TEST_ASSERT_TRUE(known);
    for (size_t j = i + 1; j < kErrCount; ++j) {
      TEST_ASSERT_TRUE(info(kAllErrors[j]).code != a.code);
      TEST_ASSERT_TRUE(kAllErrors[j] != kAllErrors[i]);
    }
  }
  // Documented in rest-api.md.
  TEST_ASSERT_EQUAL_UINT16(400, info(Err::Json).status);
  TEST_ASSERT_EQUAL_UINT16(400, info(Err::Invalid).status);
  TEST_ASSERT_EQUAL_UINT16(400, info(Err::Range).status);
  TEST_ASSERT_EQUAL_UINT16(400, info(Err::Length).status);
  TEST_ASSERT_EQUAL_UINT16(400, info(Err::Format).status);
  TEST_ASSERT_EQUAL_UINT16(400, info(Err::Cross).status);
  TEST_ASSERT_EQUAL_UINT16(401, info(Err::Auth).status);
  TEST_ASSERT_EQUAL_UINT16(403, info(Err::Csrf).status);
  TEST_ASSERT_EQUAL_UINT16(403, info(Err::Forbidden).status);
  TEST_ASSERT_EQUAL_UINT16(409, info(Err::Busy).status);
  TEST_ASSERT_EQUAL_UINT16(409, info(Err::Link).status);
  TEST_ASSERT_EQUAL_UINT16(413, info(Err::TooLarge).status);
  TEST_ASSERT_EQUAL_UINT16(429, info(Err::Locked).status);
  TEST_ASSERT_EQUAL_UINT16(503, info(Err::NotReady).status);
  TEST_ASSERT_TRUE(info(Err::Auth).code == "auth");
  TEST_ASSERT_TRUE(info(Err::TooLarge).code == "too_large");
  TEST_ASSERT_TRUE(info(Err::NotReady).code == "not_ready");
}

}  // namespace

void run_http_tests() {
  RUN_TEST(test_x_e4m_only_exactly_one);
  RUN_TEST(test_json_content_type);
  RUN_TEST(test_octet_content_type);
  RUN_TEST(test_content_length_table);
  RUN_TEST(test_path_clean_table);
  RUN_TEST(test_api_path_prefix);
  RUN_TEST(test_error_table_is_closed_and_consistent);
}
