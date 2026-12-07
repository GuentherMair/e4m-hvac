#include <unity.h>

#include <cmath>
#include <string>

#include "api_suites.hpp"
#include "e4m/api/json_util.hpp"

using namespace e4m;
using namespace e4m::api;

namespace {

Request body_req(const std::string& b) {
  Request r;
  r.method = Method::Post;
  r.body = b;
  return r;
}

void test_respond_error_shapes() {
  Response r;
  respond_error(r, Err::Range, "setpoint");
  TEST_ASSERT_EQUAL_UINT16(400, r.status);
  TEST_ASSERT_TRUE(r.content_type == ContentType::Json);
  TEST_ASSERT_EQUAL_STRING("{\"error\":\"range\",\"field\":\"setpoint\"}",
                           std::string(r.body()).c_str());
  r.reset();
  respond_error(r, Err::Auth);
  TEST_ASSERT_EQUAL_UINT16(401, r.status);
  TEST_ASSERT_EQUAL_STRING("{\"error\":\"auth\"}",
                           std::string(r.body()).c_str());
}

void test_respond_empty_and_ok() {
  Response r;
  respond_empty(r, 204);
  TEST_ASSERT_EQUAL_UINT16(204, r.status);
  TEST_ASSERT_EQUAL_UINT(0, r.body_len);
  TEST_ASSERT_TRUE(r.content_type == ContentType::None);
  r.reset();
  respond_ok(r, 202);
  TEST_ASSERT_EQUAL_UINT16(202, r.status);
  TEST_ASSERT_EQUAL_STRING("{\"ok\":true}", std::string(r.body()).c_str());
}

void test_respond_json_failed_writer_gives_500() {
  Response r;
  auto w = r.json_writer();
  w.begin_object().key("a");  // incomplete document
  respond_json(r, 200, w);
  TEST_ASSERT_EQUAL_UINT16(500, r.status);
  TEST_ASSERT_EQUAL_STRING("{\"error\":\"internal\"}",
                           std::string(r.body()).c_str());
}

void test_respond_json_overflow_gives_500() {
  Response r;
  auto w = r.json_writer();
  w.begin_array();
  for (int i = 0; i < 5000; ++i) w.value(int64_t{1234567});
  w.end_array();
  respond_json(r, 200, w);
  TEST_ASSERT_EQUAL_UINT16(500, r.status);
}

struct ParseCase {
  const char* name;
  std::string body;
  uint16_t status;  // 0 = ok
  const char* code;
};

void test_parse_json_object_table() {
  const ParseCase cases[] = {
      {"object", "{\"a\":1}", 0, ""},
      {"empty object", "{}", 0, ""},
      {"empty body", "", 400, "json"},
      {"whitespace", "  \n", 400, "json"},
      {"truncated", "{\"a\":", 400, "json"},
      {"trailing", "{} {}", 400, "json"},
      {"duplicate", "{\"a\":1,\"a\":2}", 400, "json"},
      {"array", "[1]", 400, "invalid"},
      {"string", "\"x\"", 400, "invalid"},
      {"number", "1", 400, "invalid"},
      {"null", "null", 400, "invalid"},
      {"bom", "\xEF\xBB\xBF{}", 400, "json"},
      {"raw control", "{\"a\":\"x\ty\"}", 400, "json"},
      {"deep", "{\"a\":{\"b\":{\"c\":{\"d\":{\"e\":{\"f\":{\"g\":1}}}}}}}", 400,
       "json"},
      {"nan", "{\"a\":NaN}", 400, "json"},
  };
  for (const ParseCase& c : cases) {
    Response r;
    json::Document doc;
    const bool ok = parse_json_object(body_req(c.body), doc, r);
    if (c.status == 0) {
      TEST_ASSERT_TRUE_MESSAGE(ok, c.name);
      TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, r.status, c.name);
    } else {
      TEST_ASSERT_FALSE_MESSAGE(ok, c.name);
      TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.status, r.status, c.name);
      const std::string want =
          std::string("{\"error\":\"") + c.code + "\"}";
      TEST_ASSERT_EQUAL_STRING_MESSAGE(want.c_str(),
                                       std::string(r.body()).c_str(), c.name);
    }
  }
}

void test_too_many_tokens_is_json_error() {
  std::string b = "{";
  for (int i = 0; i < 60; ++i) {
    if (i) b += ",";
    b += "\"k" + std::to_string(i) + "\":1";
  }
  b += "}";
  Response r;
  json::Document doc;
  TEST_ASSERT_FALSE(parse_json_object(body_req(b), doc, r));
  TEST_ASSERT_EQUAL_UINT16(400, r.status);
}

json::Document* parsed(json::Document& d, const char* text) {
  TEST_ASSERT_TRUE(d.parse(text).ok());
  return &d;
}

void test_get_string() {
  json::Document d;
  parsed(d,
         "{\"s\":\"hello\",\"n\":1,\"nul\":null,\"esc\":\"a\\u0041\\n\","
         "\"long\":\"0123456789\",\"e\":\"\"}");
  char buf[8];
  std::string_view out;
  TEST_ASSERT_EQUAL_INT(int(Get::Ok), int(get_string(d.root(), "s", buf, 8, out)));
  TEST_ASSERT_TRUE(out == "hello");
  TEST_ASSERT_EQUAL_INT(int(Get::Ok), int(get_string(d.root(), "esc", buf, 8, out)));
  TEST_ASSERT_TRUE(out == "aA\n");
  TEST_ASSERT_EQUAL_INT(int(Get::Ok), int(get_string(d.root(), "e", buf, 8, out)));
  TEST_ASSERT_TRUE(out.empty());
  TEST_ASSERT_EQUAL_INT(int(Get::Absent),
                        int(get_string(d.root(), "zz", buf, 8, out)));
  TEST_ASSERT_EQUAL_INT(int(Get::WrongType),
                        int(get_string(d.root(), "n", buf, 8, out)));
  TEST_ASSERT_EQUAL_INT(int(Get::WrongType),
                        int(get_string(d.root(), "nul", buf, 8, out)));
  TEST_ASSERT_EQUAL_INT(int(Get::TooLong),
                        int(get_string(d.root(), "long", buf, 8, out)));
  // Exactly cap-1 characters fit.
  char b11[11];
  TEST_ASSERT_EQUAL_INT(int(Get::Ok),
                        int(get_string(d.root(), "long", b11, 11, out)));
  TEST_ASSERT_EQUAL_UINT(10, out.size());
  char b10[10];
  TEST_ASSERT_EQUAL_INT(int(Get::TooLong),
                        int(get_string(d.root(), "long", b10, 10, out)));
}

void test_get_string_keeps_embedded_nul() {
  json::Document d;
  parsed(d, "{\"s\":\"a\\u0000b\"}");
  char buf[8];
  std::string_view out;
  TEST_ASSERT_EQUAL_INT(int(Get::Ok), int(get_string(d.root(), "s", buf, 8, out)));
  TEST_ASSERT_EQUAL_UINT(3, out.size());
  TEST_ASSERT_EQUAL_CHAR('\0', out[1]);
}

void test_get_bool() {
  json::Document d;
  parsed(d, "{\"t\":true,\"f\":false,\"s\":\"true\",\"n\":1,\"z\":null}");
  bool b = false;
  TEST_ASSERT_EQUAL_INT(int(Get::Ok), int(get_bool(d.root(), "t", b)));
  TEST_ASSERT_TRUE(b);
  TEST_ASSERT_EQUAL_INT(int(Get::Ok), int(get_bool(d.root(), "f", b)));
  TEST_ASSERT_FALSE(b);
  TEST_ASSERT_EQUAL_INT(int(Get::WrongType), int(get_bool(d.root(), "s", b)));
  TEST_ASSERT_EQUAL_INT(int(Get::WrongType), int(get_bool(d.root(), "n", b)));
  TEST_ASSERT_EQUAL_INT(int(Get::WrongType), int(get_bool(d.root(), "z", b)));
  TEST_ASSERT_EQUAL_INT(int(Get::Absent), int(get_bool(d.root(), "q", b)));
}

struct IntCase {
  const char* json;
  Get expect;
  int32_t value;
};

void test_get_int32_table() {
  const IntCase cases[] = {
      {"{\"v\":0}", Get::Ok, 0},
      {"{\"v\":22}", Get::Ok, 22},
      {"{\"v\":22.0}", Get::Ok, 22},
      {"{\"v\":2.2e1}", Get::Ok, 22},
      {"{\"v\":-5}", Get::Ok, -5},
      {"{\"v\":2147483647}", Get::Ok, 2147483647},
      {"{\"v\":-2147483648}", Get::Ok, INT32_MIN},
      {"{\"v\":2147483648}", Get::Range, 0},
      {"{\"v\":-2147483649}", Get::Range, 0},
      {"{\"v\":9223372036854775807}", Get::Range, 0},
      {"{\"v\":9223372036854775808}", Get::Range, 0},
      {"{\"v\":1e30}", Get::Range, 0},
      {"{\"v\":-1e30}", Get::Range, 0},
      {"{\"v\":1e999}", Get::Range, 0},
      {"{\"v\":22.5}", Get::WrongType, 0},
      {"{\"v\":\"22\"}", Get::WrongType, 0},
      {"{\"v\":true}", Get::WrongType, 0},
      {"{\"v\":null}", Get::WrongType, 0},
      {"{\"v\":[1]}", Get::WrongType, 0},
      {"{}", Get::Absent, 0},
  };
  for (const IntCase& c : cases) {
    json::Document d;
    parsed(d, c.json);
    int32_t v = 12345;
    const Get g = get_int32(d.root(), "v", v);
    TEST_ASSERT_EQUAL_INT_MESSAGE(int(c.expect), int(g), c.json);
    if (c.expect == Get::Ok) TEST_ASSERT_EQUAL_INT32_MESSAGE(c.value, v, c.json);
  }
}

void test_get_float_table() {
  struct C {
    const char* json;
    Get expect;
    float value;
  };
  const C cases[] = {
      {"{\"v\":21.5}", Get::Ok, 21.5f},
      {"{\"v\":-0.1}", Get::Ok, -0.1f},
      {"{\"v\":22}", Get::Ok, 22.0f},
      {"{\"v\":1e38}", Get::Ok, 1e38f},
      {"{\"v\":1e39}", Get::Range, 0},
      {"{\"v\":-1e39}", Get::Range, 0},
      {"{\"v\":1e999}", Get::Range, 0},
      {"{\"v\":\"21.5\"}", Get::WrongType, 0},
      {"{\"v\":null}", Get::WrongType, 0},
      {"{\"v\":false}", Get::WrongType, 0},
      {"{}", Get::Absent, 0},
  };
  for (const C& c : cases) {
    json::Document d;
    parsed(d, c.json);
    float v = 0;
    const Get g = get_float(d.root(), "v", v);
    TEST_ASSERT_EQUAL_INT_MESSAGE(int(c.expect), int(g), c.json);
    if (c.expect == Get::Ok) {
      TEST_ASSERT_TRUE_MESSAGE(std::isfinite(v), c.json);
      TEST_ASSERT_EQUAL_FLOAT_MESSAGE(c.value, v, c.json);
    }
  }
}

void test_err_of() {
  TEST_ASSERT_TRUE(err_of(Get::Absent) == Err::Invalid);
  TEST_ASSERT_TRUE(err_of(Get::WrongType) == Err::Invalid);
  TEST_ASSERT_TRUE(err_of(Get::TooLong) == Err::Length);
  TEST_ASSERT_TRUE(err_of(Get::Range) == Err::Range);
}

void test_query_u32_table() {
  struct C {
    const char* q;
    QueryU32 expect;
    uint32_t value;
  };
  const C cases[] = {
      {"", QueryU32::Absent, 0},
      {"since=5", QueryU32::Ok, 5},
      {"since=0", QueryU32::Ok, 0},
      {"x=1&since=42&y=2", QueryU32::Ok, 42},
      {"since=4294967295", QueryU32::Ok, 4294967295u},
      {"since=4294967296", QueryU32::Bad, 0},
      {"since=99999999999", QueryU32::Bad, 0},
      {"since=", QueryU32::Bad, 0},
      {"since", QueryU32::Bad, 0},
      {"since=-1", QueryU32::Bad, 0},
      {"since=1.5", QueryU32::Bad, 0},
      {"since=0x10", QueryU32::Bad, 0},
      {"since=%31", QueryU32::Bad, 0},
      {"since=1&since=2", QueryU32::Bad, 0},
      {"since=1&since=1", QueryU32::Bad, 0},
      {"sinceX=1", QueryU32::Absent, 0},
      {"xsince=1", QueryU32::Absent, 0},
      {"Since=1", QueryU32::Absent, 0},
      {"&&", QueryU32::Absent, 0},
      {"since=7&", QueryU32::Ok, 7},
      {"since= 7", QueryU32::Bad, 0},
      {"a=since=7", QueryU32::Absent, 0},
  };
  for (const C& c : cases) {
    uint32_t v = 777;
    const QueryU32 r = query_u32(c.q, "since", v);
    TEST_ASSERT_EQUAL_INT_MESSAGE(int(c.expect), int(r), c.q);
    if (c.expect == QueryU32::Ok) {
      TEST_ASSERT_TRUE_MESSAGE(v == c.value, c.q);
    }
  }
}

}  // namespace

void run_json_util_tests() {
  RUN_TEST(test_respond_error_shapes);
  RUN_TEST(test_respond_empty_and_ok);
  RUN_TEST(test_respond_json_failed_writer_gives_500);
  RUN_TEST(test_respond_json_overflow_gives_500);
  RUN_TEST(test_parse_json_object_table);
  RUN_TEST(test_too_many_tokens_is_json_error);
  RUN_TEST(test_get_string);
  RUN_TEST(test_get_string_keeps_embedded_nul);
  RUN_TEST(test_get_bool);
  RUN_TEST(test_get_int32_table);
  RUN_TEST(test_get_float_table);
  RUN_TEST(test_err_of);
  RUN_TEST(test_query_u32_table);
}
