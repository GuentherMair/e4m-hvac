#include <unity.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "e4m/json/json.hpp"
#include "test_util.hpp"

using namespace e4m::json;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

// Writes `build` into an exact-size heap buffer of `cap` bytes.
template <typename F>
std::string write_with_cap(size_t cap, F build, bool& ok, WriteError& err,
                           size_t& size) {
  std::unique_ptr<char[]> buf(new char[cap == 0 ? 1 : cap]);
  Writer w(buf.get(), cap);
  build(w);
  ok = w.ok();
  err = w.error();
  size = w.size();
  if (cap > 0) TEST_ASSERT_EQUAL_CHAR('\0', buf[w.size()]);
  return std::string(w.view());
}

}  // namespace

// ---- escaping -----------------------------------------------------------

struct EscapeCase {
  std::string_view in;
  std::string_view out;  // the JSON text of the string, quotes included
};

void test_escape_table() {
  const EscapeCase cases[] = {
      {""sv, "\"\""sv},
      {"abc"sv, "\"abc\""sv},
      {"\""sv, "\"\\\"\""sv},
      {"\\"sv, "\"\\\\\""sv},
      {"/"sv, "\"/\""sv},
      {"\b"sv, "\"\\b\""sv},
      {"\f"sv, "\"\\f\""sv},
      {"\n"sv, "\"\\n\""sv},
      {"\r"sv, "\"\\r\""sv},
      {"\t"sv, "\"\\t\""sv},
      {"\x01"sv, "\"\\u0001\""sv},
      {"\x1f"sv, "\"\\u001f\""sv},
      {"\x0b"sv, "\"\\u000b\""sv},
      {"\0"sv, "\"\\u0000\""sv},
      {"a\0b"sv, "\"a\\u0000b\""sv},
      {" "sv, "\" \""sv},
      {"\x7f"sv, "\"\x7f\""sv},
      {"a\"b\\c"sv, "\"a\\\"b\\\\c\""sv},
      {"\xC3\xA9"sv, "\"\xC3\xA9\""sv},                      // e acute
      {"\xE6\x97\xA5\xE6\x9C\xAC"sv, "\"\xE6\x97\xA5\xE6\x9C\xAC\""sv},
      {"\xF0\x9F\x98\x80"sv, "\"\xF0\x9F\x98\x80\""sv},      // U+1F600
      {"\xF4\x8F\xBF\xBF"sv, "\"\xF4\x8F\xBF\xBF\""sv},      // U+10FFFF
      {"\xE2\x80\xA8"sv, "\"\xE2\x80\xA8\""sv},              // U+2028 raw
      // Malformed UTF-8 becomes U+FFFD per bad byte.
      {"\xC3"sv, "\"\xEF\xBF\xBD\""sv},
      {"\x80"sv, "\"\xEF\xBF\xBD\""sv},
      {"\xFF"sv, "\"\xEF\xBF\xBD\""sv},
      {"\xC0\x80"sv, "\"\xEF\xBF\xBD\xEF\xBF\xBD\""sv},
      {"\xE2\x82"sv, "\"\xEF\xBF\xBD\xEF\xBF\xBD\""sv},
      {"\xED\xA0\x80"sv, "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\""sv},
      {"\xF4\x90\x80\x80"sv, "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\""sv},
      {"a\xC3z"sv, "\"a\xEF\xBF\xBDz\""sv},
  };
  int idx = 0;
  for (const EscapeCase& c : cases) {
    char buf[128];
    Writer w(buf);
    w.value(c.in);
    if (!w.ok() || w.view() != c.out) CASE_FAIL(idx, c.in, "value escape");
    // Keys use the same routine.
    Writer k(buf);
    k.begin_object().key(c.in).value(1).end_object();
    const std::string want = "{" + std::string(c.out) + ":1}";
    if (!k.ok() || k.view() != want) CASE_FAIL(idx, c.in, "key escape");
    ++idx;
  }
}

void test_all_control_characters_are_escaped() {
  for (int c = 0; c < 0x20; ++c) {
    char buf[16];
    Writer w(buf);
    const char ch = static_cast<char>(c);
    w.value(std::string_view(&ch, 1));
    TEST_ASSERT_TRUE(w.ok());
    for (char o : w.view()) {
      TEST_ASSERT_TRUE(static_cast<unsigned char>(o) >= 0x20);
    }
    // The output decodes back to the original byte.
    Document d;
    TEST_ASSERT_TRUE(d.parse(w.view()).ok());
    char out[4];
    const Unescaped u = d.root().unescape(out, sizeof out);
    TEST_ASSERT_TRUE(u.ok);
    TEST_ASSERT_EQUAL_UINT(1, u.size);
    TEST_ASSERT_EQUAL_CHAR(ch, out[0]);
  }
}

void test_value_const_char_is_a_string_not_a_bool() {
  char buf[32];
  Writer w(buf);
  w.begin_array().value("on").value(std::string("x")).end_array();
  ASSERT_SV("[\"on\",\"x\"]", w.view());
  Writer n(buf);
  const char* p = nullptr;
  n.value(p);
  TEST_ASSERT_FALSE(n.ok());
  TEST_ASSERT_TRUE(n.error() == WriteError::BadState);
}

// ---- numbers ------------------------------------------------------------

struct FloatCase {
  float v;
  uint8_t decimals;
  std::string_view out;
};

void test_float_format_table() {
  const FloatCase cases[] = {
      {22.0f, 1, "22.0"},
      {23.5f, 1, "23.5"},
      {8.64f, 1, "8.6"},
      {0.0f, 1, "0.0"},
      {-0.0f, 1, "0.0"},
      {-0.04f, 1, "0.0"},
      {-0.06f, 1, "-0.1"},
      {0.05f, 1, "0.1"},
      {0.25f, 1, "0.3"},    // exact tie rounds away from zero
      {-0.25f, 1, "-0.3"},
      {0.75f, 1, "0.8"},
      {0.125f, 2, "0.13"},
      {2.5f, 0, "3.0"},     // no decimals still prints one digit
      {0.5f, 0, "1.0"},
      {0.4f, 0, "0.0"},
      {1.5f, 0, "2.0"},
      {-1.5f, 0, "-2.0"},
      {99.96f, 1, "100.0"},
      {9.99f, 1, "10.0"},
      {99.99f, 0, "100.0"},
      {0.1f, 9, "0.100000001"},
      {22.4f, 3, "22.4"},
      {22.4f, 9, "22.399999619"},
      {22.0f, 0, "22.0"},
      {22.0f, 9, "22.0"},
      {22.0f, 200, "22.0"},  // clamped to 9 decimals
      {-22.5f, 1, "-22.5"},
      {100.0f, 3, "100.0"},
      {0.001f, 3, "0.001"},
      {1.0e-5f, 9, "0.00001"},
      {1.0e-10f, 9, "0.0"},
      {-1.0e-10f, 9, "0.0"},
      {1.17549435e-38f, 9, "0.0"},  // smallest normal
      {1.0e-45f, 9, "0.0"},         // smallest denormal
      {16777216.0f, 1, "16777216.0"},
      {1.0e9f, 2, "1000000000.0"},
      {123456.7f, 1, "123456.7"},
      {1008.3f, 1, "1008.3"},
      {41.2f, 1, "41.2"},
      {152.3f, 1, "152.3"},
      {520.0f, 1, "520.0"},
      {22.45f, 1, "22.5"},   // 22.4500008 in binary
      {8.65f, 1, "8.6"},     // 8.6499996 in binary: exact value decides
      {2.675f, 2, "2.67"},
      {3.4028235e38f, 2, "340282346638528859811704183484516925440.0"},
      {-3.4028235e38f, 0, "-340282346638528859811704183484516925440.0"},
      {1.0e20f, 1, "100000002004087734272.0"},
      {-1.0f, 1, "-1.0"},
      {1.0f, 9, "1.0"},
      {0.999999999f, 9, "1.0"},
      {0.5f, 9, "0.5"},
  };
  int idx = 0;
  for (const FloatCase& c : cases) {
    char buf[96];
    Writer w(buf);
    w.value(c.v, c.decimals);
    if (!w.ok() || w.view() != c.out) {
      char m[200];
      std::snprintf(m, sizeof m, "case %d v=%.9g d=%d want %.*s got %.*s", idx,
                    static_cast<double>(c.v), c.decimals,
                    static_cast<int>(c.out.size()), c.out.data(),
                    static_cast<int>(w.size()), w.c_str());
      TEST_FAIL_MESSAGE(m);
    }
    ++idx;
  }
}

void test_float_is_never_scientific() {
  const float vals[] = {1e-30f, 1e30f, 3.4e38f, -2.5e-20f, 6.02e23f, 1e10f};
  for (float v : vals) {
    char buf[96];
    Writer w(buf);
    w.value(v, 9);
    TEST_ASSERT_TRUE(w.ok());
    TEST_ASSERT_NULL(std::strchr(w.c_str(), 'e'));
    TEST_ASSERT_NULL(std::strchr(w.c_str(), 'E'));
  }
}

void test_integer_format() {
  struct C {
    int64_t v;
    std::string_view out;
  };
  const C cases[] = {
      {0, "0"},
      {1, "1"},
      {-1, "-1"},
      {17, "17"},
      {2147483647, "2147483647"},
      {-2147483648LL, "-2147483648"},
      {4294967296LL, "4294967296"},
      {INT64_MAX, "9223372036854775807"},
      {INT64_MIN, "-9223372036854775808"},
  };
  for (const C& c : cases) {
    char buf[32];
    Writer w(buf);
    w.value(c.v);
    ASSERT_SV(c.out, w.view());
  }
  char buf[32];
  Writer u(buf);
  u.value(UINT64_MAX);
  ASSERT_SV("18446744073709551615", u.view());
  Writer z(buf);
  z.value(uint64_t{0});
  ASSERT_SV("0", z.view());
}

void test_value_accepts_every_integer_type() {
  char buf[128];
  Writer w(buf);
  w.begin_array();
  w.value(static_cast<int8_t>(-5));
  w.value(static_cast<uint8_t>(250));
  w.value(static_cast<int16_t>(-300));
  w.value(static_cast<uint16_t>(60000));
  w.value(static_cast<int32_t>(-70000));
  w.value(static_cast<uint32_t>(4000000000u));
  w.value(static_cast<long>(-9));
  w.value(static_cast<unsigned long>(9));
  w.value(static_cast<long long>(-10));
  w.value(static_cast<unsigned long long>(10));
  w.value(static_cast<size_t>(11));
  w.value(42);
  w.end_array();
  ASSERT_SV("[-5,250,-300,60000,-70000,4000000000,-9,9,-10,10,11,42]",
            w.view());
}

void test_non_finite_floats_are_a_sticky_error() {
  const float bad[] = {kNaN, kInf, -kInf};
  for (float v : bad) {
    char buf[64];
    Writer w(buf);
    w.begin_object().key("a").value(1).key("t").value(v, 1);
    TEST_ASSERT_FALSE(w.ok());
    TEST_ASSERT_TRUE(w.error() == WriteError::NonFinite);
    // Nothing of the bad value, not even the comma or colon.
    ASSERT_SV("{\"a\":1,\"t\":", w.view());
    const size_t before = w.size();
    w.key("b").value(2).end_object();
    TEST_ASSERT_EQUAL_UINT(before, w.size());
    TEST_ASSERT_TRUE(w.error() == WriteError::NonFinite);
    TEST_ASSERT_FALSE(w.complete());
    TEST_ASSERT_FALSE(w.finish().has_value());
  }
}

void test_non_finite_at_root_and_in_array_writes_nothing() {
  char buf[32];
  Writer w(buf);
  w.begin_array().value(1).value(kNaN, 2);
  ASSERT_SV("[1", w.view());
  Writer r(buf);
  r.value(kInf, 1);
  TEST_ASSERT_EQUAL_UINT(0, r.size());
  TEST_ASSERT_EQUAL_CHAR('\0', buf[0]);
}

// ---- structure ----------------------------------------------------------

void test_golden_state_document() {
  char buf[512];
  Writer w(buf);
  w.begin_object()
      .key("link").value(true)
      .key("power").value("on")
      .key("mode").value("cool")
      .key("setpoint").value(22.0f, 1)
      .key("fan").value("auto")
      .key("vane").value("auto")
      .key("wide_vane").value("c")
      .key("isee").value(false)
      .key("room_temp").value(23.5f, 1)
      .key("operating").value(true)
      .key("compressor_hz").value(30)
      .key("remote_active").value(false)
      .end_object();
  TEST_ASSERT_TRUE(w.complete());
  ASSERT_SV(
      "{\"link\":true,\"power\":\"on\",\"mode\":\"cool\",\"setpoint\":22.0,"
      "\"fan\":\"auto\",\"vane\":\"auto\",\"wide_vane\":\"c\",\"isee\":false,"
      "\"room_temp\":23.5,\"operating\":true,\"compressor_hz\":30,"
      "\"remote_active\":false}",
      *w.finish());
}

void test_golden_env_document_with_nesting() {
  char buf[512];
  Writer w(buf);
  w.begin_object()
      .key("schema").value(1)
      .key("seq").value(uint32_t{1042})
      .key("ts").value(int64_t{1796050000})
      .key("temperature").value(22.4f, 1)
      .key("dew_point").value(8.6f, 1)
      .key("valid").begin_object().key("climate").value(true).key("iaq").value(
          false).end_object()
      .key("empty_a").begin_array().end_array()
      .key("empty_o").begin_object().end_object()
      .key("list").begin_array().value(1).value("x").null().begin_array()
      .value(2.5f, 1).end_array().begin_object().key("k").null().end_object()
      .end_array()
      .end_object();
  TEST_ASSERT_TRUE(w.complete());
  ASSERT_SV(
      "{\"schema\":1,\"seq\":1042,\"ts\":1796050000,\"temperature\":22.4,"
      "\"dew_point\":8.6,\"valid\":{\"climate\":true,\"iaq\":false},"
      "\"empty_a\":[],\"empty_o\":{},\"list\":[1,\"x\",null,[2.5],"
      "{\"k\":null}]}",
      w.view());
}

void test_root_scalars_and_empty_containers() {
  char buf[32];
  {
    Writer w(buf);
    w.value("x");
    TEST_ASSERT_TRUE(w.complete());
    ASSERT_SV("\"x\"", w.view());
  }
  {
    Writer w(buf);
    w.value(-3);
    ASSERT_SV("-3", w.view());
    TEST_ASSERT_TRUE(w.complete());
  }
  {
    Writer w(buf);
    w.value(true);
    ASSERT_SV("true", w.view());
  }
  {
    Writer w(buf);
    w.null();
    ASSERT_SV("null", w.view());
  }
  {
    Writer w(buf);
    w.begin_object().end_object();
    ASSERT_SV("{}", w.view());
  }
  {
    Writer w(buf);
    w.begin_array().end_array();
    ASSERT_SV("[]", w.view());
  }
}

void test_incomplete_documents_are_not_complete() {
  char buf[32];
  Writer w(buf);
  TEST_ASSERT_FALSE(w.complete());  // nothing written yet
  w.begin_object();
  TEST_ASSERT_TRUE(w.ok());
  TEST_ASSERT_FALSE(w.complete());
  TEST_ASSERT_FALSE(w.finish().has_value());
  TEST_ASSERT_EQUAL_UINT(1, w.depth());
  w.end_object();
  TEST_ASSERT_TRUE(w.complete());
  TEST_ASSERT_EQUAL_UINT(0, w.depth());
}

struct StateCase {
  const char* name;
  void (*run)(Writer&);
  std::string_view written;  // output at the moment of the error
};

void test_grammar_misuse_is_a_sticky_error() {
  const StateCase cases[] = {
      {"value without key in object",
       [](Writer& w) { w.begin_object().value(1); }, "{"},
      {"string without key in object",
       [](Writer& w) { w.begin_object().value("x"); }, "{"},
      {"container without key in object",
       [](Writer& w) { w.begin_object().begin_array(); }, "{"},
      {"key in array", [](Writer& w) { w.begin_array().key("a"); }, "["},
      {"key at root", [](Writer& w) { w.key("a"); }, ""},
      {"key twice",
       [](Writer& w) { w.begin_object().key("a").key("b"); }, "{\"a\":"},
      {"end_object with pending key",
       [](Writer& w) { w.begin_object().key("a").end_object(); }, "{\"a\":"},
      {"end_array closing an object",
       [](Writer& w) { w.begin_object().end_array(); }, "{"},
      {"end_object closing an array",
       [](Writer& w) { w.begin_array().end_object(); }, "["},
      {"end at root", [](Writer& w) { w.end_object(); }, ""},
      {"end_array at root", [](Writer& w) { w.end_array(); }, ""},
      {"second root value", [](Writer& w) { w.value(1).value(2); }, "1"},
      {"second root container",
       [](Writer& w) { w.begin_array().end_array().begin_array(); }, "[]"},
      {"root after object",
       [](Writer& w) { w.begin_object().end_object().null(); }, "{}"},
      {"key after complete object",
       [](Writer& w) { w.begin_object().end_object().key("a"); }, "{}"},
  };
  for (const StateCase& c : cases) {
    char buf[64];
    Writer w(buf);
    c.run(w);
    if (w.ok() || w.error() != WriteError::BadState) {
      TEST_FAIL_MESSAGE(c.name);
    }
    if (w.view() != c.written) TEST_FAIL_MESSAGE(c.name);
    TEST_ASSERT_FALSE(w.complete());
    // Sticky: nothing more is written, and the first error is kept.
    w.begin_object().key("x").value(1).end_object();
    if (w.view() != c.written) TEST_FAIL_MESSAGE(c.name);
    TEST_ASSERT_TRUE(w.error() == WriteError::BadState);
  }
}

void test_depth_limit() {
  char buf[256];
  Writer ok(buf);
  for (size_t i = 0; i < kWriterMaxDepth; ++i) ok.begin_array();
  TEST_ASSERT_TRUE(ok.ok());
  TEST_ASSERT_EQUAL_UINT(kWriterMaxDepth, ok.depth());
  for (size_t i = 0; i < kWriterMaxDepth; ++i) ok.end_array();
  TEST_ASSERT_TRUE(ok.complete());

  Writer over(buf);
  for (size_t i = 0; i < kWriterMaxDepth + 1; ++i) over.begin_array();
  TEST_ASSERT_FALSE(over.ok());
  TEST_ASSERT_TRUE(over.error() == WriteError::DepthLimit);
  TEST_ASSERT_EQUAL_UINT(kWriterMaxDepth, over.size());
}

void test_reset_clears_state() {
  char buf[32];
  Writer w(buf);
  w.begin_object().value(1);
  TEST_ASSERT_FALSE(w.ok());
  w.reset();
  TEST_ASSERT_TRUE(w.ok());
  TEST_ASSERT_EQUAL_UINT(0, w.size());
  TEST_ASSERT_EQUAL_CHAR('\0', buf[0]);
  w.begin_array().value(1).end_array();
  ASSERT_SV("[1]", w.view());
}

// ---- capacity -----------------------------------------------------------

void build_sample(Writer& w) {
  w.begin_object()
      .key("a\n").value("x\"y\xC3\xA9\x01")
      .key("n").value(-12)
      .key("f").value(22.0f, 1)
      .key("l").begin_array().value(true).null().end_array()
      .end_object();
}

void test_capacity_sweep_never_writes_past_the_buffer() {
  const std::string want =
      "{\"a\\n\":\"x\\\"y\xC3\xA9\\u0001\",\"n\":-12,\"f\":22.0,"
      "\"l\":[true,null]}";
  for (size_t cap = 0; cap <= want.size() + 3; ++cap) {
    bool ok;
    WriteError err;
    size_t size;
    const std::string got = write_with_cap(cap, build_sample, ok, err, size);
    if (cap >= want.size() + 1) {
      TEST_ASSERT_TRUE(ok);
      TEST_ASSERT_TRUE(err == WriteError::None);
      TEST_ASSERT_EQUAL_UINT(want.size(), size);
      ASSERT_SV(want, got);
    } else {
      TEST_ASSERT_FALSE(ok);
      TEST_ASSERT_TRUE(err == WriteError::Overflow);
      TEST_ASSERT_TRUE(size < (cap == 0 ? 1 : cap));
      TEST_ASSERT_TRUE(want.compare(0, got.size(), got) == 0);  // a prefix
    }
  }
}

void test_exact_capacity_and_one_less() {
  char exact[6];  // "[1,2]" is 5 bytes + NUL
  Writer a(exact);
  a.begin_array().value(1).value(2).end_array();
  TEST_ASSERT_TRUE(a.ok());
  TEST_ASSERT_EQUAL_UINT(5, a.size());
  ASSERT_SV("[1,2]", a.view());
  TEST_ASSERT_EQUAL_CHAR('\0', exact[5]);

  char small[5];
  Writer b(small);
  b.begin_array().value(1).value(2).end_array();
  TEST_ASSERT_FALSE(b.ok());
  TEST_ASSERT_TRUE(b.error() == WriteError::Overflow);
  TEST_ASSERT_EQUAL_CHAR('\0', small[b.size()]);
}

void test_capacity_one_and_zero() {
  char one[1];
  Writer w(one);
  TEST_ASSERT_TRUE(w.ok());  // nothing written yet
  TEST_ASSERT_EQUAL_CHAR('\0', one[0]);
  TEST_ASSERT_EQUAL_UINT(0, w.size());
  w.null();
  TEST_ASSERT_FALSE(w.ok());
  TEST_ASSERT_TRUE(w.error() == WriteError::Overflow);
  TEST_ASSERT_EQUAL_UINT(0, w.size());
  TEST_ASSERT_EQUAL_CHAR('\0', one[0]);

  Writer none(nullptr, 0);
  TEST_ASSERT_FALSE(none.ok());
  none.begin_object().end_object();
  TEST_ASSERT_EQUAL_UINT(0, none.size());
  Writer nullbuf(nullptr, 10);
  TEST_ASSERT_FALSE(nullbuf.ok());
  nullbuf.value(1);
  TEST_ASSERT_EQUAL_UINT(0, nullbuf.size());
  char z[4];
  Writer zero(z, 0);
  TEST_ASSERT_FALSE(zero.ok());
  zero.value(1);
  TEST_ASSERT_EQUAL_UINT(0, zero.size());
}

void test_canary_bytes_after_the_buffer_survive() {
  for (size_t cap = 1; cap < 40; ++cap) {
    unsigned char mem[64];
    std::memset(mem, 0xAA, sizeof mem);
    Writer w(reinterpret_cast<char*>(mem), cap);
    build_sample(w);
    for (size_t i = cap; i < sizeof mem; ++i) {
      TEST_ASSERT_EQUAL_HEX8(0xAA, mem[i]);
    }
  }
}

void test_std_array_constructor() {
  std::array<char, 8> a{};
  Writer w(a);
  w.value("abcdefghi");  // 11 bytes with quotes
  TEST_ASSERT_FALSE(w.ok());
  TEST_ASSERT_EQUAL_UINT(8, w.capacity());
}

void test_2kb_document_fits_and_parses() {
  // The largest document we publish: a discovery message of up to 2 KB.
  char buf[2049];
  Writer w(buf);
  w.begin_object().key("name").value("Climate").key("modes").begin_array();
  const char* const modes[] = {"off", "auto", "cool",
                              "dry", "fan_only", "heat"};
  for (const char* m : modes) w.value(m);
  w.end_array().key("tmpl").value(std::string(1700, 'x'));
  w.key("dev").begin_object().key("ids").begin_array().value("abc123")
      .end_array().key("mf").value("e4m-hvac").end_object().end_object();
  TEST_ASSERT_TRUE(w.complete());
  TEST_ASSERT_TRUE(w.size() <= 2048);
  Document d;
  const ParseResult r = d.parse(w.view());
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_EQUAL_UINT(1700, d.root().get("tmpl").as_string_view()->size());
}

void run_writer_tests() {
  RUN_TEST(test_escape_table);
  RUN_TEST(test_all_control_characters_are_escaped);
  RUN_TEST(test_value_const_char_is_a_string_not_a_bool);
  RUN_TEST(test_float_format_table);
  RUN_TEST(test_float_is_never_scientific);
  RUN_TEST(test_integer_format);
  RUN_TEST(test_value_accepts_every_integer_type);
  RUN_TEST(test_non_finite_floats_are_a_sticky_error);
  RUN_TEST(test_non_finite_at_root_and_in_array_writes_nothing);
  RUN_TEST(test_golden_state_document);
  RUN_TEST(test_golden_env_document_with_nesting);
  RUN_TEST(test_root_scalars_and_empty_containers);
  RUN_TEST(test_incomplete_documents_are_not_complete);
  RUN_TEST(test_grammar_misuse_is_a_sticky_error);
  RUN_TEST(test_depth_limit);
  RUN_TEST(test_reset_clears_state);
  RUN_TEST(test_capacity_sweep_never_writes_past_the_buffer);
  RUN_TEST(test_exact_capacity_and_one_less);
  RUN_TEST(test_capacity_one_and_zero);
  RUN_TEST(test_canary_bytes_after_the_buffer_survive);
  RUN_TEST(test_std_array_constructor);
  RUN_TEST(test_2kb_document_fits_and_parses);
}
