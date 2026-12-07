#include <unity.h>

#include <cstring>
#include <string>

#include "e4m/json/json.hpp"
#include "test_util.hpp"

using namespace e4m::json;

namespace {

const char kDoc[] =
    "{\"s\":\"x\",\"i\":2,\"f\":2.5,\"t\":true,\"fl\":false,\"z\":null,"
    "\"a\":[1,\"2\"],\"o\":{\"k\":1},\"e\":\"\",\"big\":1e999,\"neg\":-7,"
    "\"str_num\":\"22\",\"str_bool\":\"true\"}";

struct Kind {
  const char* key;
  Type type;
  bool str, i64, dbl, flt, boolean;
  size_t size;
};

const Kind kKinds[] = {
    //  key        type           str    i64    dbl    flt    bool   size
    {"s", Type::String, true, false, false, false, false, 0},
    {"i", Type::Number, false, true, true, true, false, 0},
    {"f", Type::Number, false, false, true, true, false, 0},
    {"t", Type::Bool, false, false, false, false, true, 0},
    {"fl", Type::Bool, false, false, false, false, true, 0},
    {"z", Type::Null, false, false, false, false, false, 0},
    {"a", Type::Array, false, false, false, false, false, 2},
    {"o", Type::Object, false, false, false, false, false, 1},
    {"e", Type::String, true, false, false, false, false, 0},
    {"big", Type::Number, false, false, false, false, false, 0},
    {"neg", Type::Number, false, true, true, true, false, 0},
    {"str_num", Type::String, true, false, false, false, false, 0},
    {"str_bool", Type::String, true, false, false, false, false, 0},
    {"nope", Type::Missing, false, false, false, false, false, 0},
};

}  // namespace

void test_type_mismatch_table() {
  Exact in(kDoc);
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view()).ok());
  const Value root = d.root();
  for (const Kind& k : kKinds) {
    const Value v = root.get(k.key);
    char out[8];
    auto check = [&](bool cond, const char* what) {
      if (!cond) {
        char m[96];
        std::snprintf(m, sizeof m, "key %s: %s", k.key, what);
        TEST_FAIL_MESSAGE(m);
      }
    };
    check(v.type() == k.type, "type");
    check(v.valid() == (k.type != Type::Missing), "valid");
    check(static_cast<bool>(v) == v.valid(), "operator bool");
    check(v.is_string() == (k.type == Type::String), "is_string");
    check(v.is_number() == (k.type == Type::Number), "is_number");
    check(v.is_bool() == (k.type == Type::Bool), "is_bool");
    check(v.is_null() == (k.type == Type::Null), "is_null");
    check(v.is_array() == (k.type == Type::Array), "is_array");
    check(v.is_object() == (k.type == Type::Object), "is_object");
    check(v.as_string_view().has_value() == k.str, "as_string_view");
    check(v.as_int64().has_value() == k.i64, "as_int64");
    check(v.as_double().has_value() == k.dbl, "as_double");
    check(v.as_float().has_value() == k.flt, "as_float");
    check(v.as_bool().has_value() == k.boolean, "as_bool");
    check(v.as_number_text().has_value() == (k.type == Type::Number),
          "as_number_text");
    check(v.size() == k.size, "size");
    check(v.unescape(out, sizeof out).ok == k.str, "unescape");
    check(v.equals("x") == (std::string(k.key) == "s"), "equals");
    // Non-containers have nothing to look into.
    if (k.type != Type::Object) check(!v.get("k").valid(), "get on non-object");
    if (k.type != Type::Array) check(!v.at(0).valid(), "at on non-array");
    if (k.type != Type::Array) check(v.elements().size() == 0, "elements");
    if (k.type != Type::Object) check(v.members().size() == 0, "members");
  }
}

void test_values_read_back_exactly() {
  Exact in(kDoc);
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view()).ok());
  const Value r = d.root();
  ASSERT_SV("x", *r.get("s").as_string_view());
  ASSERT_SV("", *r.get("e").as_string_view());
  TEST_ASSERT_EQUAL_INT64(2, *r.get("i").as_int64());
  TEST_ASSERT_EQUAL_INT64(-7, *r.get("neg").as_int64());
  TEST_ASSERT_TRUE(2.5 == *r.get("f").as_double());
  TEST_ASSERT_EQUAL_FLOAT(2.5f, *r.get("f").as_float());
  TEST_ASSERT_TRUE(*r.get("t").as_bool());
  TEST_ASSERT_FALSE(*r.get("fl").as_bool());
  ASSERT_SV("2.5", *r.get("f").as_number_text());
  ASSERT_SV("1e999", *r.get("big").as_number_text());
  TEST_ASSERT_EQUAL_INT64(1, *r.get("a").at(0).as_int64());
  ASSERT_SV("2", *r.get("a").at(1).as_string_view());
  TEST_ASSERT_EQUAL_INT64(1, *r.get("o").get("k").as_int64());
}

// Legacy H-02: {"fan":2} read as a string gave a null pointer and a crash.
void test_wrong_types_never_become_strings() {
  const std::string_view docs[] = {
      "{\"fan\":2}"sv,        "{\"fan\":2.5}"sv,   "{\"fan\":true}"sv,
      "{\"fan\":false}"sv,    "{\"fan\":null}"sv,  "{\"fan\":[]}"sv,
      "{\"fan\":[\"auto\"]}"sv, "{\"fan\":{}}"sv,  "{\"fan\":{\"a\":1}}"sv,
      "{\"fan\":-0}"sv,       "{\"fan\":1e2}"sv,
  };
  for (std::string_view t : docs) {
    Exact in(t);
    Document d;
    TEST_ASSERT_TRUE(d.parse(in.view()).ok());
    const Value fan = d.root().get("fan");
    TEST_ASSERT_TRUE(fan.valid());
    TEST_ASSERT_FALSE(fan.as_string_view().has_value());
    TEST_ASSERT_FALSE(fan.equals("auto"));
    char out[8] = {'?'};
    const Unescaped u = fan.unescape(out, sizeof out);
    TEST_ASSERT_FALSE(u.ok);
    TEST_ASSERT_EQUAL_CHAR('\0', out[0]);
  }
  Document d;
  TEST_ASSERT_TRUE(d.parse("{\"power\":1,\"mode\":\"cool\"}").ok());
  TEST_ASSERT_FALSE(d.root().get("power").as_string_view().has_value());
  TEST_ASSERT_TRUE(d.root().get("mode").as_string_view().has_value());
}

void test_missing_handle_is_inert() {
  const Value v;
  TEST_ASSERT_FALSE(v.valid());
  TEST_ASSERT_TRUE(v.type() == Type::Missing);
  TEST_ASSERT_FALSE(v.is_null());
  TEST_ASSERT_FALSE(v.as_string_view().has_value());
  TEST_ASSERT_FALSE(v.as_int64().has_value());
  TEST_ASSERT_FALSE(v.as_double().has_value());
  TEST_ASSERT_FALSE(v.as_float().has_value());
  TEST_ASSERT_FALSE(v.as_bool().has_value());
  TEST_ASSERT_FALSE(v.as_number_text().has_value());
  TEST_ASSERT_FALSE(v.equals(""));
  TEST_ASSERT_EQUAL_UINT(0, v.size());
  TEST_ASSERT_FALSE(v.get("a").valid());
  TEST_ASSERT_FALSE(v.at(0).valid());
  for (Value e : v.elements()) {
    (void)e;
    TEST_FAIL_MESSAGE("elements of a Missing handle");
  }
  for (Member m : v.members()) {
    (void)m;
    TEST_FAIL_MESSAGE("members of a Missing handle");
  }
  char out[4];
  TEST_ASSERT_FALSE(v.unescape(out, sizeof out).ok);
  TEST_ASSERT_FALSE(v.unescape(nullptr, 0).ok);

  Document d;
  TEST_ASSERT_TRUE(d.parse("{\"a\":{\"b\":[1]}}").ok());
  // A long chain through absent members stays safe.
  TEST_ASSERT_FALSE(
      d.root().get("x").get("y").at(3).get("z").as_bool().has_value());
  TEST_ASSERT_EQUAL_INT64(
      1, *d.root().get("a").get("b").at(0).as_int64());
}

void test_null_is_a_value_not_missing() {
  Document d;
  TEST_ASSERT_TRUE(d.parse("{\"temp\":null}").ok());
  const Value t = d.root().get("temp");
  TEST_ASSERT_TRUE(t.valid());
  TEST_ASSERT_TRUE(t.is_null());
  TEST_ASSERT_FALSE(t.as_double().has_value());
  TEST_ASSERT_FALSE(d.root().get("other").valid());
}

void test_array_access() {
  Document d;
  TEST_ASSERT_TRUE(d.parse("[10,[20,30],{\"k\":40},\"s\",null]").ok());
  const Value a = d.root();
  TEST_ASSERT_EQUAL_UINT(5, a.size());
  TEST_ASSERT_EQUAL_INT64(10, *a.at(0).as_int64());
  TEST_ASSERT_EQUAL_UINT(2, a.at(1).size());
  TEST_ASSERT_EQUAL_INT64(30, *a.at(1).at(1).as_int64());
  TEST_ASSERT_EQUAL_INT64(40, *a.at(2).get("k").as_int64());
  ASSERT_SV("s", *a.at(3).as_string_view());
  TEST_ASSERT_TRUE(a.at(4).is_null());
  TEST_ASSERT_FALSE(a.at(5).valid());
  TEST_ASSERT_FALSE(a.at(1000).valid());
  TEST_ASSERT_FALSE(a.at(static_cast<size_t>(-1)).valid());
}

void test_iteration() {
  Document d;
  TEST_ASSERT_TRUE(
      d.parse("{\"arr\":[1,[2,3],{\"x\":4},5],\"obj\":{\"p\":true,\"q\":[]},"
              "\"last\":\"end\"}")
          .ok());
  std::string keys;
  for (Member m : d.root().members()) {
    keys += std::string(*m.key.as_string_view()) + ",";
  }
  TEST_ASSERT_EQUAL_STRING("arr,obj,last,", keys.c_str());

  const Value arr = d.root().get("arr");
  TEST_ASSERT_EQUAL_UINT(4, arr.elements().size());
  std::string kinds;
  for (Value e : arr.elements()) {
    kinds += e.is_number() ? 'n' : e.is_array() ? 'a' :
             e.is_object() ? 'o' : '?';
  }
  TEST_ASSERT_EQUAL_STRING("naon", kinds.c_str());

  // Iterating a nested container yields only its own children.
  size_t inner = 0;
  for (Value e : arr.at(1).elements()) {
    ++inner;
    (void)e;
  }
  TEST_ASSERT_EQUAL_UINT(2, inner);
  size_t pairs = 0;
  for (Member m : d.root().get("obj").members()) {
    ++pairs;
    TEST_ASSERT_TRUE(m.key.is_string());
    TEST_ASSERT_TRUE(m.value.valid());
  }
  TEST_ASSERT_EQUAL_UINT(2, pairs);
  TEST_ASSERT_EQUAL_UINT(0, d.root().get("obj").get("q").elements().size());

  // Empty containers iterate zero times; so do wrong kinds.
  TEST_ASSERT_TRUE(d.parse("[]").ok());
  TEST_ASSERT_TRUE(d.root().elements().begin() == d.root().elements().end());
  TEST_ASSERT_TRUE(d.parse("{}").ok());
  TEST_ASSERT_TRUE(d.root().members().begin() == d.root().members().end());
  TEST_ASSERT_TRUE(d.parse("{\"a\":1}").ok());
  TEST_ASSERT_EQUAL_UINT(0, d.root().elements().size());  // object, not array
  TEST_ASSERT_TRUE(d.parse("[1]").ok());
  TEST_ASSERT_EQUAL_UINT(0, d.root().members().size());
}

void test_get_decodes_keys() {
  Document d;
  TEST_ASSERT_TRUE(
      d.parse("{\"a\\u0062\":1,\"q\\\"t\":2,\"\":3,\"\\u00e9\":4,"
              "\"\xF0\x9F\x98\x80\":5,\"n\\u0000l\":6}")
          .ok());
  TEST_ASSERT_EQUAL_INT64(1, *d.root().get("ab").as_int64());
  TEST_ASSERT_FALSE(d.root().get("a\\u0062").valid());  // plain text, no escape
  TEST_ASSERT_EQUAL_INT64(2, *d.root().get("q\"t").as_int64());
  TEST_ASSERT_FALSE(d.root().get("q\\\"t").valid());
  TEST_ASSERT_EQUAL_INT64(3, *d.root().get("").as_int64());
  TEST_ASSERT_EQUAL_INT64(4, *d.root().get("\xC3\xA9").as_int64());
  TEST_ASSERT_EQUAL_INT64(5, *d.root().get("\xF0\x9F\x98\x80").as_int64());
  TEST_ASSERT_EQUAL_INT64(6, *d.root().get("n\0l"sv).as_int64());
  TEST_ASSERT_FALSE(d.root().get("n").valid());
  TEST_ASSERT_FALSE(d.root().get("a").valid());
  TEST_ASSERT_FALSE(d.root().get("abc").valid());
  TEST_ASSERT_FALSE(d.root().get("A").valid());
}

void test_equals() {
  Document d;
  TEST_ASSERT_TRUE(d.parse("[\"cool\",\"co\\u006fl\",\"\",\"a\\\\b\"]").ok());
  TEST_ASSERT_TRUE(d.root().at(0).equals("cool"));
  TEST_ASSERT_TRUE(d.root().at(1).equals("cool"));
  TEST_ASSERT_FALSE(d.root().at(0).equals("Cool"));
  TEST_ASSERT_FALSE(d.root().at(0).equals("coo"));
  TEST_ASSERT_FALSE(d.root().at(0).equals("cool "));
  TEST_ASSERT_TRUE(d.root().at(2).equals(""));
  TEST_ASSERT_FALSE(d.root().at(2).equals("x"));
  TEST_ASSERT_TRUE(d.root().at(3).equals("a\\b"));
  TEST_ASSERT_FALSE(d.root().at(3).equals("a\\\\b"));
}

void test_iequals_folds_ascii_only() {
  Document d;
  TEST_ASSERT_TRUE(
      d.parse("[\"Cool\",\"COOL\",\"c\\u006fol\",\"\\u00c9a\",\"x\",5]").ok());
  const Value a = d.root();
  TEST_ASSERT_TRUE(a.at(0).iequals("cool"));
  TEST_ASSERT_TRUE(a.at(1).iequals("cool"));
  TEST_ASSERT_TRUE(a.at(1).iequals("CoOl"));
  TEST_ASSERT_TRUE(a.at(2).iequals("COOL"));
  TEST_ASSERT_FALSE(a.at(0).iequals("coo"));
  TEST_ASSERT_FALSE(a.at(0).iequals("cools"));
  TEST_ASSERT_FALSE(a.at(0).iequals(""));
  TEST_ASSERT_FALSE(a.at(3).iequals("\xC3\xA9" "a"));  // only ASCII folds
  TEST_ASSERT_TRUE(a.at(3).iequals("\xC3\x89" "A"));
  TEST_ASSERT_FALSE(a.at(4).iequals("y"));
  TEST_ASSERT_FALSE(a.at(5).iequals("5"));  // not a string
  TEST_ASSERT_FALSE(a.at(6).iequals("x"));  // missing
}

// ---- unescape -----------------------------------------------------------

struct Unesc {
  std::string_view raw;
  std::string_view out;
};

void test_unescape_table() {
  const Unesc cases[] = {
      {""sv, ""sv},
      {"abc"sv, "abc"sv},
      {"a\\nb"sv, "a\nb"sv},
      {"\\\"\\\\\\/\\b\\f\\n\\r\\t"sv, "\"\\/\b\f\n\r\t"sv},
      {"\\u0041"sv, "A"sv},
      {"\\u00e9"sv, "\xC3\xA9"sv},
      {"\\u00E9"sv, "\xC3\xA9"sv},
      {"\\u20ac"sv, "\xE2\x82\xAC"sv},
      {"\\ud83d\\ude00"sv, "\xF0\x9F\x98\x80"sv},
      {"\\uD83D\\uDE00"sv, "\xF0\x9F\x98\x80"sv},
      {"\\udbff\\udfff"sv, "\xF4\x8F\xBF\xBF"sv},
      {"\\ud800\\udc00"sv, "\xF0\x90\x80\x80"sv},
      {"\\u0000"sv, "\0"sv},
      {"a\\u0000b"sv, "a\0b"sv},
      {"\\u007f"sv, "\x7f"sv},
      {"\\uffff"sv, "\xEF\xBF\xBF"sv},
      {"\xC3\xA9\xE6\x97\xA5"sv, "\xC3\xA9\xE6\x97\xA5"sv},
      {"\\\\u0041"sv, "\\u0041"sv},
  };
  int idx = 0;
  for (const Unesc& c : cases) {
    char out[64];
    std::memset(out, 'Z', sizeof out);
    const Unescaped u = unescape(c.raw, out, sizeof out);
    if (!u.ok || u.truncated || u.size != c.out.size() ||
        std::memcmp(out, c.out.data(), c.out.size()) != 0 ||
        out[u.size] != '\0') {
      CASE_FAIL(idx, c.raw, "unescape");
    }
    ++idx;
  }
}

void test_unescape_truncation_never_splits_a_character() {
  // "a" + e acute (2 bytes) + euro (3 bytes) + emoji (4 bytes) = 10 bytes.
  const std::string_view raw = "a\\u00e9\\u20ac\\ud83d\\ude00"sv;
  const std::string_view full = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"sv;
  // cap includes the NUL; expected bytes that fit for each cap.
  const size_t fit[] = {0, 0, 1, 1, 3, 3, 3, 6, 6, 6, 6, 10};
  for (size_t cap = 1; cap <= 11; ++cap) {
    char out[16];
    std::memset(out, 'Z', sizeof out);
    const Unescaped u = unescape(raw, out, cap);
    TEST_ASSERT_TRUE(u.ok);
    TEST_ASSERT_EQUAL_UINT(fit[cap], u.size);
    TEST_ASSERT_EQUAL(cap < 11, u.truncated);
    TEST_ASSERT_EQUAL_CHAR('\0', out[u.size]);
    TEST_ASSERT_EQUAL(0, std::memcmp(out, full.data(), u.size));
    for (size_t i = cap; i < sizeof out; ++i) {
      TEST_ASSERT_EQUAL_CHAR('Z', out[i]);
    }
  }
  // Plain ASCII.
  char o3[3];
  Unescaped u = unescape("abc"sv, o3, sizeof o3);
  TEST_ASSERT_TRUE(u.truncated);
  TEST_ASSERT_EQUAL_UINT(2, u.size);
  ASSERT_SV("ab", std::string_view(o3, 2));
  char o4[4];
  u = unescape("abc"sv, o4, sizeof o4);
  TEST_ASSERT_FALSE(u.truncated);
  TEST_ASSERT_EQUAL_UINT(3, u.size);
}

void test_unescape_rejects_malformed_raw_text_safely() {
  const std::string_view bad[] = {
      "\\q"sv,  "\\"sv,         "\\u12"sv,   "\\u12G4"sv, "\\ud800"sv,
      "\\udc00"sv, "\\ud800\\u0041"sv, "a\"b"sv,  "a\nb"sv,  "\xC3"sv,
      "\xFF"sv, "\\ud800\\"sv, "\\ud800\\u"sv,
  };
  for (std::string_view raw : bad) {
    Exact in(raw);
    char out[16];
    std::memset(out, 'Z', sizeof out);
    const Unescaped u = unescape(in.view(), out, sizeof out);
    TEST_ASSERT_FALSE(u.ok);
    TEST_ASSERT_EQUAL_CHAR('\0', out[u.size]);
    TEST_ASSERT_TRUE(u.size < sizeof out);
  }
}

void test_unescape_argument_guards() {
  char out[4] = {'Z', 'Z', 'Z', 'Z'};
  Unescaped u = unescape("a"sv, out, 0);
  TEST_ASSERT_FALSE(u.ok);
  TEST_ASSERT_EQUAL_CHAR('Z', out[0]);  // nothing written
  u = unescape("a"sv, nullptr, 4);
  TEST_ASSERT_FALSE(u.ok);
  u = unescape("a"sv, out, 1);
  TEST_ASSERT_TRUE(u.ok);
  TEST_ASSERT_TRUE(u.truncated);
  TEST_ASSERT_EQUAL_UINT(0, u.size);
  TEST_ASSERT_EQUAL_CHAR('\0', out[0]);
  u = unescape(""sv, out, 1);
  TEST_ASSERT_TRUE(u.ok);
  TEST_ASSERT_FALSE(u.truncated);
}

void test_value_unescape_matches_free_function() {
  Document d;
  TEST_ASSERT_TRUE(d.parse("{\"k\":\"a\\nb\\u00e9\"}").ok());
  char out[16];
  const Unescaped u = d.root().get("k").unescape(out, sizeof out);
  TEST_ASSERT_TRUE(u.ok);
  ASSERT_SV("a\nb\xC3\xA9", std::string_view(out, u.size));
}

void run_accessor_tests() {
  RUN_TEST(test_type_mismatch_table);
  RUN_TEST(test_values_read_back_exactly);
  RUN_TEST(test_wrong_types_never_become_strings);
  RUN_TEST(test_missing_handle_is_inert);
  RUN_TEST(test_null_is_a_value_not_missing);
  RUN_TEST(test_array_access);
  RUN_TEST(test_iteration);
  RUN_TEST(test_get_decodes_keys);
  RUN_TEST(test_equals);
  RUN_TEST(test_iequals_folds_ascii_only);
  RUN_TEST(test_unescape_table);
  RUN_TEST(test_unescape_truncation_never_splits_a_character);
  RUN_TEST(test_unescape_rejects_malformed_raw_text_safely);
  RUN_TEST(test_unescape_argument_guards);
  RUN_TEST(test_value_unescape_matches_free_function);
}
