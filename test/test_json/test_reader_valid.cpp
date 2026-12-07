#include <unity.h>

#include <string>

#include "e4m/json/json.hpp"
#include "test_util.hpp"

using namespace e4m::json;

namespace {

struct Valid {
  std::string_view text;
  Type type;
  size_t tokens;  // values plus object keys
};

// Hand-counted: a token per value and per object key.
const Valid kValid[] = {
    // scalars
    {"null"sv, Type::Null, 1},
    {"true"sv, Type::Bool, 1},
    {"false"sv, Type::Bool, 1},
    {"0"sv, Type::Number, 1},
    {"-0"sv, Type::Number, 1},
    {"1"sv, Type::Number, 1},
    {"-1"sv, Type::Number, 1},
    {"123456789012345678901234567890"sv, Type::Number, 1},
    {"1.5"sv, Type::Number, 1},
    {"-0.5"sv, Type::Number, 1},
    {"0.1e-2"sv, Type::Number, 1},
    {"1E+2"sv, Type::Number, 1},
    {"1e2"sv, Type::Number, 1},
    {"1E-2"sv, Type::Number, 1},
    {"1e999"sv, Type::Number, 1},    // grammar is fine; value overflows
    {"-1e999"sv, Type::Number, 1},
    {"1e-999"sv, Type::Number, 1},
    {"0e0"sv, Type::Number, 1},
    {"0.0"sv, Type::Number, 1},
    {"-0.0e-0"sv, Type::Number, 1},
    {"1.7976931348623157e308"sv, Type::Number, 1},
    {"5e-324"sv, Type::Number, 1},
    {"-1.5E-10"sv, Type::Number, 1},
    {"123456789012345678"sv, Type::Number, 1},
    {"1e99999999999999999999"sv, Type::Number, 1},
    // strings
    {"\"\""sv, Type::String, 1},
    {"\"a\""sv, Type::String, 1},
    {"\"\\\"\\\\\\/\\b\\f\\n\\r\\t\""sv, Type::String, 1},
    {"\"\\u0041\""sv, Type::String, 1},
    {"\"\\u00e9\""sv, Type::String, 1},
    {"\"\\uD83D\\uDE00\""sv, Type::String, 1},   // surrogate pair
    {"\"\\ud800\\udc00\""sv, Type::String, 1},   // lowest pair
    {"\"\\uDBFF\\uDFFF\""sv, Type::String, 1},   // highest pair
    {"\"\\u0000\""sv, Type::String, 1},
    {"\"\\uFFFF\""sv, Type::String, 1},
    {"\"\\\\u0041\""sv, Type::String, 1},        // escaped backslash, then u0041
    {"\"\xC3\xA9\""sv, Type::String, 1},
    {"\"\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\""sv, Type::String, 1},
    {"\"\xF0\x9F\x98\x80\""sv, Type::String, 1},
    {"\"\xE2\x80\xA8\""sv, Type::String, 1},     // raw U+2028
    {"\"\x7f\""sv, Type::String, 1},             // DEL is not a control char
    {"\"\xC2\x80\""sv, Type::String, 1},         // U+0080
    {"\"\xDF\xBF\""sv, Type::String, 1},         // U+07FF
    {"\"\xE0\xA0\x80\""sv, Type::String, 1},     // U+0800
    {"\"\xED\x9F\xBF\""sv, Type::String, 1},     // U+D7FF
    {"\"\xEE\x80\x80\""sv, Type::String, 1},     // U+E000
    {"\"\xEF\xBF\xBF\""sv, Type::String, 1},     // U+FFFF
    {"\"\xF0\x90\x80\x80\""sv, Type::String, 1}, // U+10000
    {"\"\xF4\x8F\xBF\xBF\""sv, Type::String, 1}, // U+10FFFF
    {"\"The quick brown fox, [jumps] {over}: 1,2 'the' lazy dog\""sv,
     Type::String, 1},
    // containers
    {"[]"sv, Type::Array, 1},
    {"{}"sv, Type::Object, 1},
    {"[ ]"sv, Type::Array, 1},
    {"{ }"sv, Type::Object, 1},
    {"[1]"sv, Type::Array, 2},
    {"[1,2,3]"sv, Type::Array, 4},
    {"[null,true,false]"sv, Type::Array, 4},
    {"[[]]"sv, Type::Array, 2},
    {"[[],[]]"sv, Type::Array, 3},
    {"[[1],[2,[3]]]"sv, Type::Array, 7},
    {"[1,2,3,4,5,6,7,8,9,10]"sv, Type::Array, 11},
    {"[-0,0,-0.0,0e-5]"sv, Type::Array, 5},
    {"[1e1,1E1,1e+1,1E+1,1e-1,1E-1]"sv, Type::Array, 7},
    {"[\"a\",\"b\"]"sv, Type::Array, 3},
    {"{\"a\":1}"sv, Type::Object, 3},
    {"{\"a\":1,\"b\":2}"sv, Type::Object, 5},
    {"{\"\":1}"sv, Type::Object, 3},                   // empty key
    {"{\"a\":{\"b\":{\"c\":null}}}"sv, Type::Object, 7},
    {"{\"a\":[1,{\"b\":2}]}"sv, Type::Object, 7},
    {"{\"a\":1,\"A\":2}"sv, Type::Object, 5},          // keys are case sensitive
    {"{\"a\\u0062\":1,\"ab2\":2}"sv, Type::Object, 5},
    {"{\"a\\\"b\":1}"sv, Type::Object, 3},
    {"{\"a\":\"b\"}"sv, Type::Object, 3},
    {"{\"temp\":null}"sv, Type::Object, 3},
    {" \t\r\n{ \"a\" : [ 1 , 2 ] } \n"sv, Type::Object, 5},
    {"{\"a\":1,\n\"b\":2}\r\n"sv, Type::Object, 5},
    // depth: six nested containers is the default limit
    {"[[[[[[]]]]]]"sv, Type::Array, 6},
    {"[[[[[[1]]]]]]"sv, Type::Array, 7},
    {"{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":1}}}}}}"sv, Type::Object, 13},
    // payloads from docs/spec/mqtt.md and rest-api.md
    {"{\"power\":\"on\",\"mode\":\"heat\",\"setpoint\":21}"sv, Type::Object, 7},
    {"{\"power\":\"on\",\"mode\":\"cool\",\"setpoint\":22.0,\"fan\":\"auto\","
     "\"vane\":\"auto\",\"wide_vane\":\"c\"}"sv,
     Type::Object, 13},
    {"21.5"sv, Type::Number, 1},
    {"{\"temp\":21.5}"sv, Type::Object, 3},
    {"{\"id\":17,\"ok\":false,\"error\":\"range\"}"sv, Type::Object, 7},
    {"{\"debug\":{\"mqtt_log\":true,\"packets\":true}}"sv, Type::Object, 7},
    {"{\"reboot\":true}"sv, Type::Object, 3},
    {"{\"link\":true,\"power\":\"on\",\"mode\":\"cool\",\"setpoint\":22.0,"
     "\"fan\":\"auto\",\"vane\":\"auto\",\"wide_vane\":\"c\",\"isee\":false,"
     "\"room_temp\":23.5,\"operating\":true,\"compressor_hz\":30,"
     "\"remote_active\":false}"sv,
     Type::Object, 25},
    {"{\"schema\":1,\"seq\":1042,\"ts\":1796050000,\"uptime_s\":3600,"
     "\"temperature\":22.4,\"humidity\":41.2,\"pressure\":1008.3,"
     "\"valid\":{\"climate\":true,\"iaq\":true}}"sv,
     Type::Object, 21},
    {"{\"fw\":\"1.0.0\",\"ip\":\"192.168.1.20\",\"rssi\":-58,"
     "\"uptime_s\":86400,\"heap_free\":182000,\"reset\":\"power_on\"}"sv,
     Type::Object, 13},
};

}  // namespace

void test_valid_corpus() {
  TEST_ASSERT_TRUE(sizeof kValid / sizeof kValid[0] >= 60);
  int idx = 0;
  for (const Valid& v : kValid) {
    Exact in(v.text);
    Document doc;
    const ParseResult r = doc.parse(in.view());
    if (!r.ok()) {
      char m[80];
      std::snprintf(m, sizeof m, "rejected: %s at %zu", error_name(r.error),
                    r.offset);
      CASE_FAIL(idx, v.text, m);
    }
    if (doc.root().type() != v.type) CASE_FAIL(idx, v.text, "root type");
    if (doc.token_count() != v.tokens) {
      char m[80];
      std::snprintf(m, sizeof m, "tokens %zu want %zu", doc.token_count(),
                    v.tokens);
      CASE_FAIL(idx, v.text, m);
    }
    ++idx;
  }
}

void test_valid_corpus_survives_full_traversal() {
  // Reading every value of every valid document must be safe.
  for (const Valid& v : kValid) {
    Exact in(v.text);
    Document doc;
    TEST_ASSERT_TRUE(doc.parse(in.view()).ok());
    size_t seen = 0;
    struct Walk {
      static void go(const Value& x, size_t& n) {
        ++n;
        char out[8];
        (void)x.as_int64();
        (void)x.as_double();
        (void)x.as_float();
        (void)x.as_bool();
        (void)x.unescape(out, sizeof out);
        for (Value e : x.elements()) go(e, n);
        for (Member m : x.members()) {
          (void)m.key.unescape(out, sizeof out);
          go(m.value, n);
        }
      }
    };
    Walk::go(doc.root(), seen);
    // Values only: every token that is not an object key.
    size_t keys = 0;
    struct Keys {
      static void go(const Value& x, size_t& k) {
        for (Value e : x.elements()) go(e, k);
        for (Member m : x.members()) {
          ++k;
          go(m.value, k);
        }
      }
    };
    Keys::go(doc.root(), keys);
    TEST_ASSERT_EQUAL_UINT(doc.token_count(), seen + keys);
  }
}

void test_valid_scalar_values() {
  Document d;
  TEST_ASSERT_TRUE(d.parse("true").ok());
  TEST_ASSERT_TRUE(*d.root().as_bool());
  TEST_ASSERT_TRUE(d.parse("false").ok());
  TEST_ASSERT_FALSE(*d.root().as_bool());
  TEST_ASSERT_TRUE(d.parse("null").ok());
  TEST_ASSERT_TRUE(d.root().is_null());
  TEST_ASSERT_TRUE(d.root().valid());
  TEST_ASSERT_TRUE(d.parse("  \"hi\"  ").ok());
  ASSERT_SV("hi", *d.root().as_string_view());
}

void test_object_order_and_lookup() {
  Document d;
  TEST_ASSERT_TRUE(d.parse("{\"b\":1,\"a\":2,\"c\":3}").ok());
  std::string order;
  for (Member m : d.root().members()) {
    order += std::string(*m.key.as_string_view());
  }
  TEST_ASSERT_EQUAL_STRING("bac", order.c_str());
  TEST_ASSERT_EQUAL_INT64(2, *d.root().get("a").as_int64());
  TEST_ASSERT_EQUAL_INT64(3, *d.root().get("c").as_int64());
  TEST_ASSERT_FALSE(d.root().get("d").valid());
}

void run_valid_tests() {
  RUN_TEST(test_valid_corpus);
  RUN_TEST(test_valid_corpus_survives_full_traversal);
  RUN_TEST(test_valid_scalar_values);
  RUN_TEST(test_object_order_and_lookup);
}
