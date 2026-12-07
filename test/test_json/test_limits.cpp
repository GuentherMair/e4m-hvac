#include <unity.h>

#include <string>

#include "e4m/json/json.hpp"
#include "test_util.hpp"

using namespace e4m::json;

namespace {

std::string nested_arrays(size_t n) {
  return std::string(n, '[') + std::string(n, ']');
}

std::string nested_objects(size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i) s += "{\"k\":";
  s += "1";
  s += std::string(n, '}');
  return s;
}

// Array of `n` ones: n + 1 tokens.
std::string ones(size_t n) {
  std::string s = "[";
  for (size_t i = 0; i < n; ++i) s += (i ? ",1" : "1");
  return s + "]";
}

ParseResult parse_str(const std::string& s, const ParseLimits& l = ParseLimits()) {
  Exact in(s);
  Document d;
  return d.parse(in.view(), l);
}

}  // namespace

void test_default_limits() {
  const ParseLimits l;
  TEST_ASSERT_EQUAL_UINT(96, l.max_tokens);
  TEST_ASSERT_EQUAL_UINT(6, l.max_depth);
  TEST_ASSERT_EQUAL_UINT(4096, l.max_input);
}

void test_depth_at_and_over_the_limit() {
  for (size_t n = 0; n <= 6; ++n) {
    TEST_ASSERT_TRUE(parse_str(nested_arrays(n == 0 ? 1 : n)).ok());
  }
  for (size_t n = 7; n <= 40; ++n) {
    const ParseResult a = parse_str(nested_arrays(n));
    TEST_ASSERT_TRUE(a.error == Error::TooDeep);
    TEST_ASSERT_EQUAL_UINT(6, a.offset);
  }
  TEST_ASSERT_TRUE(parse_str(nested_objects(6)).ok());
  TEST_ASSERT_TRUE(parse_str(nested_objects(7)).error == Error::TooDeep);
  // Mixed nesting counts the same.
  TEST_ASSERT_TRUE(parse_str("[{\"a\":[{\"a\":[{}]}]}]").ok());
  TEST_ASSERT_TRUE(parse_str("[{\"a\":[{\"a\":[{\"a\":[]}]}]}]").error ==
                   Error::TooDeep);
}

void test_depth_is_configurable_and_capped() {
  ParseLimits l;
  l.max_depth = 0;
  TEST_ASSERT_TRUE(parse_str("1", l).ok());
  TEST_ASSERT_TRUE(parse_str("\"x\"", l).ok());
  TEST_ASSERT_TRUE(parse_str("[]", l).error == Error::TooDeep);
  TEST_ASSERT_TRUE(parse_str("{}", l).error == Error::TooDeep);
  l.max_depth = 1;
  TEST_ASSERT_TRUE(parse_str("[1,2]", l).ok());
  TEST_ASSERT_TRUE(parse_str("[[]]", l).error == Error::TooDeep);
  l.max_depth = kMaxDepthLimit;
  TEST_ASSERT_TRUE(parse_str(nested_arrays(kMaxDepthLimit), l).ok());
  TEST_ASSERT_TRUE(parse_str(nested_arrays(kMaxDepthLimit + 1), l).error ==
                   Error::TooDeep);
  // Asking for more than the cap does not overrun the parser stack.
  l.max_depth = 255;
  TEST_ASSERT_TRUE(parse_str(nested_arrays(kMaxDepthLimit), l).ok());
  TEST_ASSERT_TRUE(parse_str(nested_arrays(kMaxDepthLimit + 1), l).error ==
                   Error::TooDeep);
  TEST_ASSERT_TRUE(parse_str(nested_arrays(2000), l).error == Error::TooDeep);
}

void test_token_limit_at_and_over() {
  TEST_ASSERT_TRUE(parse_str(ones(94)).ok());
  const ParseResult at = parse_str(ones(95));  // 96 tokens
  TEST_ASSERT_TRUE(at.ok());
  const ParseResult over = parse_str(ones(96));  // 97 tokens
  TEST_ASSERT_TRUE(over.error == Error::TooManyTokens);
  TEST_ASSERT_TRUE(parse_str(ones(1000)).error == Error::TooManyTokens);

  // Object keys are tokens too: 47 pairs = 95, 48 pairs = 97.
  auto pairs = [](size_t n) {
    std::string s = "{";
    for (size_t i = 0; i < n; ++i) {
      s += (i ? ",\"k" : "\"k") + std::to_string(i) + "\":1";
    }
    return s + "}";
  };
  TEST_ASSERT_TRUE(parse_str(pairs(47)).ok());
  TEST_ASSERT_TRUE(parse_str(pairs(48)).error == Error::TooManyTokens);
}

void test_token_limit_is_configurable_and_clamped_to_the_pool() {
  ParseLimits l;
  l.max_tokens = 3;
  TEST_ASSERT_TRUE(parse_str("[1,2]", l).ok());
  TEST_ASSERT_TRUE(parse_str("[1,2,3]", l).error == Error::TooManyTokens);
  l.max_tokens = 0;
  TEST_ASSERT_TRUE(parse_str("1", l).error == Error::TooManyTokens);

  // A smaller pool wins over a larger limit.
  BasicDocument<4> small;
  ParseLimits big;
  big.max_tokens = 1000;
  TEST_ASSERT_TRUE(small.parse("[1,2,3]", big).ok());
  TEST_ASSERT_EQUAL_UINT(4, small.token_count());
  TEST_ASSERT_TRUE(small.parse("[1,2,3,4]", big).error ==
                   Error::TooManyTokens);

  // A larger pool is usable once the limit allows it.
  BasicDocument<300> large;
  ParseLimits lim;
  lim.max_tokens = 300;
  const std::string s = ones(250);
  TEST_ASSERT_TRUE(large.parse(s, lim).ok());
  TEST_ASSERT_EQUAL_UINT(251, large.token_count());
  TEST_ASSERT_TRUE(large.parse(s).error == Error::TooManyTokens);  // 96 default
}

void test_input_size_at_and_over_the_limit() {
  // 4096 bytes: a string of 4094 characters plus two quotes.
  const std::string at = "\"" + std::string(4094, 'a') + "\"";
  TEST_ASSERT_EQUAL_UINT(4096, at.size());
  TEST_ASSERT_TRUE(parse_str(at).ok());
  const std::string over = "\"" + std::string(4095, 'a') + "\"";
  const ParseResult r = parse_str(over);
  TEST_ASSERT_TRUE(r.error == Error::TooLarge);
  TEST_ASSERT_EQUAL_UINT(4096, r.offset);
  // Trailing whitespace counts towards the size.
  TEST_ASSERT_TRUE(parse_str("1" + std::string(4095, ' ')).ok());
  TEST_ASSERT_TRUE(parse_str("1" + std::string(4096, ' ')).error ==
                   Error::TooLarge);

  ParseLimits l;
  l.max_input = 0;
  TEST_ASSERT_TRUE(parse_str("1", l).error == Error::TooLarge);
  TEST_ASSERT_TRUE(parse_str("", l).error == Error::Empty);
  l.max_input = 7;
  TEST_ASSERT_TRUE(parse_str("[1,2,3]", l).ok());
  TEST_ASSERT_TRUE(parse_str("[1,2,33]", l).error == Error::TooLarge);
  l.max_input = 65535;
  const std::string big = "\"" + std::string(60000, 'x') + "\"";
  TEST_ASSERT_TRUE(parse_str(big, l).ok());
  Exact in(big);
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view(), l).ok());
  TEST_ASSERT_EQUAL_UINT(60000, d.root().as_string_view()->size());
  TEST_ASSERT_TRUE(parse_str(std::string(65536, ' '), l).error ==
                   Error::TooLarge);
}

void test_large_input_with_many_small_tokens_stays_bounded() {
  // Hostile shapes must end in an error, never run away.
  TEST_ASSERT_TRUE(parse_str(std::string(4096, '[')).error == Error::TooDeep);
  // A bare '{' needs a key next, so it fails on syntax before depth.
  TEST_ASSERT_TRUE(parse_str(std::string(4096, '{')).error == Error::Syntax);
  std::string objs;
  while (objs.size() < 4000) objs += "{\"a\":";
  TEST_ASSERT_TRUE(parse_str(objs).error == Error::TooDeep);
  std::string commas = "[" + std::string(4000, ',') + "]";
  TEST_ASSERT_TRUE(parse_str(commas).error == Error::Syntax);
  std::string zeros = "[" + std::string(2000, '0') + "]";
  TEST_ASSERT_TRUE(parse_str(zeros).error == Error::BadNumber);
  std::string digits = "[1" + std::string(3000, '9') + "]";
  TEST_ASSERT_TRUE(parse_str(digits).ok());
  TEST_ASSERT_TRUE(parse_str("[" + std::string(2000, '"') + "]").error !=
                   Error::None);
}

void test_reparse_reuses_the_document() {
  Document d;
  TEST_ASSERT_TRUE(d.parse("[1,2,3]").ok());
  TEST_ASSERT_EQUAL_UINT(4, d.token_count());
  TEST_ASSERT_TRUE(d.parse("7").ok());
  TEST_ASSERT_EQUAL_UINT(1, d.token_count());
  TEST_ASSERT_EQUAL_INT64(7, *d.root().as_int64());
  TEST_ASSERT_FALSE(d.parse("[").ok());
  TEST_ASSERT_EQUAL_UINT(0, d.token_count());
  TEST_ASSERT_FALSE(d.root().valid());
  // Handles taken before a re-parse stay memory safe (bounds are checked).
  TEST_ASSERT_TRUE(d.parse("[1,2,3,4,5,6,7,8]").ok());
  const Value last = d.root().at(7);
  TEST_ASSERT_TRUE(d.parse("1").ok());
  (void)last.as_int64();
  (void)last.get("x");
  (void)last.type();
}

void test_default_document_is_empty_and_safe() {
  Document d;
  TEST_ASSERT_EQUAL_UINT(0, d.token_count());
  TEST_ASSERT_FALSE(d.root().valid());
  TEST_ASSERT_TRUE(d.root().type() == Type::Missing);
  TEST_ASSERT_FALSE(d.root().get("a").valid());
  TEST_ASSERT_FALSE(d.root().at(0).valid());
}

void run_limit_tests() {
  RUN_TEST(test_default_limits);
  RUN_TEST(test_depth_at_and_over_the_limit);
  RUN_TEST(test_depth_is_configurable_and_capped);
  RUN_TEST(test_token_limit_at_and_over);
  RUN_TEST(test_token_limit_is_configurable_and_clamped_to_the_pool);
  RUN_TEST(test_input_size_at_and_over_the_limit);
  RUN_TEST(test_large_input_with_many_small_tokens_stays_bounded);
  RUN_TEST(test_reparse_reuses_the_document);
  RUN_TEST(test_default_document_is_empty_and_safe);
}
