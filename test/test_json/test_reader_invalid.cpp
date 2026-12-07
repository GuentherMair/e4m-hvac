#include <unity.h>

#include <string>

#include "e4m/json/json.hpp"
#include "test_util.hpp"

using namespace e4m::json;

namespace {

constexpr size_t kAny = static_cast<size_t>(-1);

struct Invalid {
  std::string_view text;
  Error error;
  size_t offset;  // kAny when only the error kind is pinned
};

const Invalid kInvalid[] = {
    // empty and byte order mark
    {""sv, Error::Empty, 0},
    {" "sv, Error::Empty, 1},
    {" \t\r\n"sv, Error::Empty, 4},
    {"\xEF\xBB\xBF{}"sv, Error::Bom, 0},
    {"\xEF\xBB\xBF"sv, Error::Bom, 0},
    {"\xEF\xBB\xBF\"a\""sv, Error::Bom, 0},
    // truncated documents
    {"{"sv, Error::UnexpectedEnd, 1},
    {"["sv, Error::UnexpectedEnd, 1},
    {"{\"a\""sv, Error::UnexpectedEnd, 4},
    {"{\"a\":"sv, Error::UnexpectedEnd, 5},
    {"{\"a\":1"sv, Error::UnexpectedEnd, 6},
    {"{\"a\":1,"sv, Error::UnexpectedEnd, 7},
    {"[1,"sv, Error::UnexpectedEnd, 3},
    {"[1"sv, Error::UnexpectedEnd, 2},
    {"\"abc"sv, Error::UnexpectedEnd, 4},
    {"tru"sv, Error::UnexpectedEnd, 3},
    {"nul"sv, Error::UnexpectedEnd, 3},
    {"fals"sv, Error::UnexpectedEnd, 4},
    {"[[[1]]"sv, Error::UnexpectedEnd, kAny},
    // structure
    {"[1,]"sv, Error::Syntax, 3},
    {"{\"a\":1,}"sv, Error::Syntax, 7},
    {"[,1]"sv, Error::Syntax, 1},
    {"{,}"sv, Error::Syntax, 1},
    {"[1 2]"sv, Error::Syntax, 3},
    {"{\"a\":1 \"b\":2}"sv, Error::Syntax, 7},
    {"{\"a\" 1}"sv, Error::Syntax, 5},
    {"{a:1}"sv, Error::Syntax, 1},
    {"{'a':1}"sv, Error::Syntax, 1},
    {"['a']"sv, Error::Syntax, 1},
    {"{1:2}"sv, Error::Syntax, 1},
    {"[1:2]"sv, Error::Syntax, 2},
    {"{\"a\"::1}"sv, Error::Syntax, 5},
    {"{\"a\":}"sv, Error::Syntax, 5},
    {"[1,,2]"sv, Error::Syntax, 3},
    {"[}"sv, Error::Syntax, 1},
    {"{]"sv, Error::Syntax, 1},
    {"[1}"sv, Error::Syntax, 2},
    {"}"sv, Error::Syntax, 0},
    {"]"sv, Error::Syntax, 0},
    {","sv, Error::Syntax, 0},
    {":"sv, Error::Syntax, 0},
    {"{\"a\":1,,}"sv, Error::Syntax, 7},
    // comments, quotes, literals
    {"/* c */ 1"sv, Error::Syntax, 0},
    {"[1,/*c*/2]"sv, Error::Syntax, 3},
    {"[1] // c"sv, Error::TrailingData, 4},
    {"// c\n1"sv, Error::Syntax, 0},
    {"'a'"sv, Error::Syntax, 0},
    {"True"sv, Error::Syntax, 0},
    {"NULL"sv, Error::Syntax, 0},
    {"nulL"sv, Error::Syntax, 3},
    {"NaN"sv, Error::Syntax, 0},
    {"Infinity"sv, Error::Syntax, 0},
    {"undefined"sv, Error::Syntax, 0},
    {"[NaN]"sv, Error::Syntax, 1},
    {"+1"sv, Error::Syntax, 0},
    {".5"sv, Error::Syntax, 0},
    {"\f1"sv, Error::Syntax, 0},
    {"\v[]"sv, Error::Syntax, 0},
    {"\xC2\xA0[]"sv, Error::Syntax, 0},      // no-break space is not JSON space
    {"[1\0]"sv, Error::Syntax, 2},
    // trailing garbage
    {"{} {}"sv, Error::TrailingData, 3},
    {"1 2"sv, Error::TrailingData, 2},
    {"[]x"sv, Error::TrailingData, 2},
    {"\"a\" \"b\""sv, Error::TrailingData, 4},
    {"truefalse"sv, Error::TrailingData, 4},
    {"null,"sv, Error::TrailingData, 4},
    {"{}\0"sv, Error::TrailingData, 2},
    {"0x10"sv, Error::TrailingData, 1},
    {"1.5.5"sv, Error::TrailingData, 3},
    {"{}}"sv, Error::TrailingData, 2},
    // numbers
    {"01"sv, Error::BadNumber, 1},
    {"-01"sv, Error::BadNumber, 2},
    {"00"sv, Error::BadNumber, 1},
    {"[01]"sv, Error::BadNumber, 2},
    {"1."sv, Error::BadNumber, 2},
    {"[1.]"sv, Error::BadNumber, 3},
    {"1.e1"sv, Error::BadNumber, 2},
    {"1e"sv, Error::BadNumber, 2},
    {"1e+"sv, Error::BadNumber, 3},
    {"1E-"sv, Error::BadNumber, 3},
    {"0.e1"sv, Error::BadNumber, 2},
    {"-"sv, Error::BadNumber, 1},
    {"-a"sv, Error::BadNumber, 1},
    {"--1"sv, Error::BadNumber, 1},
    {"- 1"sv, Error::BadNumber, 1},
    {"-Infinity"sv, Error::BadNumber, 1},
    {"-NaN"sv, Error::BadNumber, 1},
    {"1e1.5"sv, Error::TrailingData, 3},
    // raw control characters in strings
    {"\"a\nb\""sv, Error::BadString, 2},
    {"\"\x01\""sv, Error::BadString, 1},
    {"\"\t\""sv, Error::BadString, 1},
    {"\"a\0b\""sv, Error::BadString, 2},
    {"\"\x1f\""sv, Error::BadString, 1},
    {"{\"a\r\":1}"sv, Error::BadString, 3},
    // escapes
    {"\"\\q\""sv, Error::BadEscape, 2},
    {"\"\\x41\""sv, Error::BadEscape, 2},
    {"\"\\U0041\""sv, Error::BadEscape, 2},
    {"\"\\'\""sv, Error::BadEscape, 2},
    {"\"\\u12\""sv, Error::BadEscape, 5},
    {"\"\\u12G4\""sv, Error::BadEscape, 5},
    {"\"\\u+123\""sv, Error::BadEscape, 3},
    {"\"\\ \""sv, Error::BadEscape, 2},
    {"\"\\\""sv, Error::UnexpectedEnd, 3},
    {"\"abc\\"sv, Error::UnexpectedEnd, 5},
    {"\"\\u00"sv, Error::UnexpectedEnd, 5},
    {"\"\\u"sv, Error::UnexpectedEnd, 3},
    // surrogates
    {"\"\\ud800\""sv, Error::BadSurrogate, 1},
    {"\"\\udbff\""sv, Error::BadSurrogate, 1},
    {"\"\\udc00\""sv, Error::BadSurrogate, 1},
    {"\"\\udfff\""sv, Error::BadSurrogate, 1},
    {"\"\\udbff\\u0041\""sv, Error::BadSurrogate, 1},
    {"\"\\ud800\\ud800\""sv, Error::BadSurrogate, 1},
    {"\"\\udc00\\ud800\""sv, Error::BadSurrogate, 1},  // reversed pair
    {"\"\\ud800x\""sv, Error::BadSurrogate, 1},
    {"\"\\ud800\\n\""sv, Error::BadSurrogate, 1},
    {"\"\\ud800\\u\""sv, Error::BadEscape, 9},
    {"\"\\ud83d\\ude00"sv, Error::UnexpectedEnd, kAny},
    // malformed UTF-8
    {"\"\xC3\""sv, Error::BadUtf8, 1},
    {"\"\xC3(\""sv, Error::BadUtf8, 1},
    {"\"\xC0\x80\""sv, Error::BadUtf8, 1},           // overlong NUL
    {"\"\xC1\xBF\""sv, Error::BadUtf8, 1},           // overlong
    {"\"\xE0\x80\x80\""sv, Error::BadUtf8, 1},       // overlong
    {"\"\xED\xA0\x80\""sv, Error::BadUtf8, 1},       // UTF-16 surrogate in UTF-8
    {"\"\xF0\x80\x80\x80\""sv, Error::BadUtf8, 1},   // overlong
    {"\"\xF4\x90\x80\x80\""sv, Error::BadUtf8, 1},   // above U+10FFFF
    {"\"\xF8\x88\x80\x80\x80\""sv, Error::BadUtf8, 1},
    {"\"\xFF\""sv, Error::BadUtf8, 1},
    {"\"\x80\""sv, Error::BadUtf8, 1},
    {"\"\xE2\x82\""sv, Error::BadUtf8, 1},           // truncated 3-byte
    {"{\"\xC3\":1}"sv, Error::BadUtf8, 2},           // in a key
    // duplicate keys, compared after unescaping
    {"{\"a\":1,\"a\":2}"sv, Error::DuplicateKey, 8},
    {"{\"a\":1,\"b\":2,\"a\":3}"sv, Error::DuplicateKey, kAny},
    {"{\"a\":1,\"\\u0061\":2}"sv, Error::DuplicateKey, kAny},
    {"{\"\\u0061\":1,\"a\":2}"sv, Error::DuplicateKey, kAny},
    {"{\"\":1,\"\":2}"sv, Error::DuplicateKey, kAny},
    {"{\"a\":{\"b\":1,\"b\":2}}"sv, Error::DuplicateKey, kAny},
    {"[{\"a\":1,\"a\":1}]"sv, Error::DuplicateKey, kAny},
    {"{\"a\\u0000\":1,\"a\\u0000\":2}"sv, Error::DuplicateKey, kAny},
    {"{\"\\ud83d\\ude00\":1,\"\xF0\x9F\x98\x80\":2}"sv, Error::DuplicateKey,
     kAny},
    {"{\"a\\/\":1,\"a/\":2}"sv, Error::DuplicateKey, kAny},
    // depth
    {"[[[[[[[]]]]]]]"sv, Error::TooDeep, 6},
    {"[[[[[[[1]]]]]]]"sv, Error::TooDeep, 6},
    {"{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":{}}}}}}}"sv, Error::TooDeep,
     kAny},
    {"[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["sv, Error::TooDeep, 6},
};

}  // namespace

void test_invalid_corpus() {
  TEST_ASSERT_TRUE(sizeof kInvalid / sizeof kInvalid[0] >= 60);
  int idx = 0;
  for (const Invalid& c : kInvalid) {
    Exact in(c.text);
    Document doc;
    const ParseResult r = doc.parse(in.view());
    if (r.ok()) CASE_FAIL(idx, c.text, "accepted");
    if (r.error != c.error) {
      char m[96];
      std::snprintf(m, sizeof m, "error %s want %s", error_name(r.error),
                    error_name(c.error));
      CASE_FAIL(idx, c.text, m);
    }
    if (c.offset != kAny && r.offset != c.offset) {
      char m[96];
      std::snprintf(m, sizeof m, "offset %zu want %zu", r.offset, c.offset);
      CASE_FAIL(idx, c.text, m);
    }
    if (r.offset > c.text.size()) CASE_FAIL(idx, c.text, "offset past input");
    // A failed parse leaves nothing readable.
    if (doc.root().valid() || doc.token_count() != 0) {
      CASE_FAIL(idx, c.text, "root readable after failure");
    }
    ++idx;
  }
}

void test_rejected_input_is_never_readable_even_after_a_good_parse() {
  Document doc;
  TEST_ASSERT_TRUE(doc.parse("{\"a\":1}").ok());
  TEST_ASSERT_TRUE(doc.root().valid());
  TEST_ASSERT_FALSE(doc.parse("{\"a\":}").ok());
  TEST_ASSERT_FALSE(doc.root().valid());
  TEST_ASSERT_FALSE(doc.root().get("a").valid());
  TEST_ASSERT_TRUE(doc.parse("[2]").ok());
  TEST_ASSERT_EQUAL_INT64(2, *doc.root().at(0).as_int64());
}

void test_every_proper_prefix_of_a_container_is_rejected() {
  const std::string_view docs[] = {
      "{\"power\":\"on\",\"mode\":\"cool\",\"setpoint\":22.5,\"x\":[1,2,{\"y\":null}]}"sv,
      "[1,\"two\\n\",[true,false,null],{\"k\":-1.5e3}]"sv,
      "\"a\\u00e9\\ud83d\\ude00z\""sv,
      "{\"a\":{\"b\":{\"c\":[[],{}]}}}"sv,
  };
  for (std::string_view d : docs) {
    for (size_t n = 0; n < d.size(); ++n) {
      Exact in(d.substr(0, n));
      Document doc;
      if (doc.parse(in.view()).ok()) {
        CASE_FAIL(static_cast<int>(n), d.substr(0, n), "prefix accepted");
      }
    }
    Exact whole(d);
    Document doc;
    TEST_ASSERT_TRUE(doc.parse(whole.view()).ok());
  }
}

void test_error_names_are_distinct_and_stable() {
  const Error all[] = {Error::None,          Error::Empty,
                       Error::Bom,           Error::TooLarge,
                       Error::Syntax,        Error::UnexpectedEnd,
                       Error::TrailingData,  Error::BadNumber,
                       Error::BadString,     Error::BadEscape,
                       Error::BadSurrogate,  Error::BadUtf8,
                       Error::DuplicateKey,  Error::TooDeep,
                       Error::TooManyTokens};
  for (size_t i = 0; i < sizeof all / sizeof all[0]; ++i) {
    for (size_t j = i + 1; j < sizeof all / sizeof all[0]; ++j) {
      TEST_ASSERT_TRUE(std::string(error_name(all[i])) !=
                       std::string(error_name(all[j])));
    }
  }
  TEST_ASSERT_EQUAL_STRING("duplicate_key", error_name(Error::DuplicateKey));
  TEST_ASSERT_EQUAL_STRING("none", error_name(Error::None));
}

void run_invalid_tests() {
  RUN_TEST(test_invalid_corpus);
  RUN_TEST(test_rejected_input_is_never_readable_even_after_a_good_parse);
  RUN_TEST(test_every_proper_prefix_of_a_container_is_rejected);
  RUN_TEST(test_error_names_are_distinct_and_stable);
}
