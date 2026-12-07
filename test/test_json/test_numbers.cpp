#include <unity.h>

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

#include "e4m/json/json.hpp"
#include "test_util.hpp"

using namespace e4m::json;

namespace {

Value parse_number(Document& d, std::string_view text) {
  TEST_ASSERT_TRUE(d.parse(text).ok());
  return d.root();
}

}  // namespace

struct IntCase {
  std::string_view text;
  bool has;
  int64_t value;
};

void test_as_int64_table() {
  const IntCase cases[] = {
      {"0"sv, true, 0},
      {"-0"sv, true, 0},
      {"1"sv, true, 1},
      {"-1"sv, true, -1},
      {"22"sv, true, 22},
      {"22.0"sv, true, 22},
      {"22.000000000000000000000"sv, true, 22},
      {"22.5"sv, false, 0},
      {"22.0000000000000000000001"sv, false, 0},
      {"2.2e1"sv, true, 22},
      {"2.25e1"sv, false, 0},
      {"1e2"sv, true, 100},
      {"1E+2"sv, true, 100},
      {"1e-2"sv, false, 0},
      {"100e-2"sv, true, 1},
      {"120e-1"sv, true, 12},
      {"0.1e1"sv, true, 1},
      {"0.0000000000000000000000001e25"sv, true, 1},
      {"10000000000000000000000e-22"sv, true, 1},
      {"0e0"sv, true, 0},
      {"0.000e5"sv, true, 0},
      {"-0.0"sv, true, 0},
      {"0e999999999999"sv, true, 0},
      {"1e0"sv, true, 1},
      {"2147483647"sv, true, 2147483647LL},
      {"2147483648"sv, true, 2147483648LL},
      {"-2147483648"sv, true, -2147483648LL},
      {"-2147483649"sv, true, -2147483649LL},
      {"9007199254740993"sv, true, 9007199254740993LL},  // beyond double
      {"9223372036854775807"sv, true, INT64_MAX},
      {"9223372036854775808"sv, false, 0},
      {"-9223372036854775808"sv, true, INT64_MIN},
      {"-9223372036854775809"sv, false, 0},
      {"1e18"sv, true, 1000000000000000000LL},
      {"9.223372036854775807e18"sv, true, INT64_MAX},
      {"9.223372036854775808e18"sv, false, 0},
      {"-9.223372036854775808e18"sv, true, INT64_MIN},
      {"9.3e18"sv, false, 0},
      {"1e19"sv, false, 0},
      {"1e20"sv, false, 0},
      {"1e999"sv, false, 0},
      {"-1e999"sv, false, 0},
      {"12345678901234567890"sv, false, 0},
      {"99999999999999999999"sv, false, 0},
      {"1e99999999999999999999"sv, false, 0},
      {"1e-99999999999999999999"sv, false, 0},
  };
  int idx = 0;
  for (const IntCase& c : cases) {
    Exact in(c.text);
    Document d;
    const Value v = parse_number(d, in.view());
    const auto got = v.as_int64();
    if (got.has_value() != c.has || (c.has && *got != c.value)) {
      CASE_FAIL(idx, c.text, "as_int64");
    }
    ++idx;
  }
}

struct DblCase {
  std::string_view text;
  double value;  // expected exactly
};

void test_as_double_exact_cases() {
  // Within the documented exact range: at most 15 digits, exponent +-22.
  const DblCase cases[] = {
      {"0"sv, 0.0},
      {"1"sv, 1.0},
      {"-1"sv, -1.0},
      {"21.5"sv, 21.5},
      {"22.0"sv, 22.0},
      {"0.1"sv, 0.1},
      {"0.2"sv, 0.2},
      {"0.3"sv, 0.3},
      {"-273.15"sv, -273.15},
      {"1008.3"sv, 1008.3},
      {"41.2"sv, 41.2},
      {"0.1e-2"sv, 0.001},
      {"1E+2"sv, 100.0},
      {"1e2"sv, 100.0},
      {"1E-2"sv, 0.01},
      {"123456789012345"sv, 123456789012345.0},
      {"1.23456789012345"sv, 1.23456789012345},
      {"9007199254740992"sv, 9007199254740992.0},
      {"1e22"sv, 1e22},
      {"1e-22"sv, 1e-22},
      {"123e20"sv, 123e20},
      {"0.00000000000000000001"sv, 1e-20},
      {"3.14159"sv, 3.14159},
      {"2.5e-3"sv, 2.5e-3},
      {"100000000000000000000"sv, 1e20},
      {"0.5"sv, 0.5},
      {"4294967295"sv, 4294967295.0},
      {"-0.000001"sv, -0.000001},
  };
  int idx = 0;
  for (const DblCase& c : cases) {
    Exact in(c.text);
    Document d;
    const auto got = parse_number(d, in.view()).as_double();
    if (!got.has_value() || *got != c.value) {
      CASE_FAIL(idx, c.text, "as_double");
    }
    ++idx;
  }
}

void test_as_double_negative_zero_and_underflow() {
  Document d;
  auto z = parse_number(d, "-0").as_double();
  TEST_ASSERT_TRUE(z.has_value());
  TEST_ASSERT_TRUE(0.0 == *z);
  TEST_ASSERT_TRUE(std::signbit(*z));
  z = parse_number(d, "0").as_double();
  TEST_ASSERT_FALSE(std::signbit(*z));
  z = parse_number(d, "-0.0e5").as_double();
  TEST_ASSERT_TRUE(std::signbit(*z));
  z = parse_number(d, "1e-999").as_double();
  TEST_ASSERT_TRUE(z.has_value());
  TEST_ASSERT_TRUE(0.0 == *z);
  TEST_ASSERT_FALSE(std::signbit(*z));
  z = parse_number(d, "-1e-999").as_double();
  TEST_ASSERT_TRUE(z.has_value());
  TEST_ASSERT_TRUE(std::signbit(*z));
  z = parse_number(d, "1e-99999999999999999999").as_double();
  TEST_ASSERT_TRUE(0.0 == *z);
  z = parse_number(d, "0e99999999999999999999").as_double();
  TEST_ASSERT_TRUE(0.0 == *z);
}

void test_as_double_overflow_is_nullopt_never_infinity() {
  const std::string_view over[] = {
      "1e999"sv,  "-1e999"sv, "1e309"sv,  "1e310"sv, "9e308"sv,
      "1e99999999999999999999"sv,  "-1e99999999999999999999"sv,
      "1e500"sv,
  };
  for (std::string_view t : over) {
    Document d;
    TEST_ASSERT_FALSE(parse_number(d, t).as_double().has_value());
    TEST_ASSERT_FALSE(parse_number(d, t).as_float().has_value());
  }
  // A 400 digit integer is out of range too.
  const std::string big = "1" + std::string(400, '0');
  Document d;
  TEST_ASSERT_TRUE(d.parse(big).ok());
  TEST_ASSERT_FALSE(d.root().as_double().has_value());
  // Just below the limit stays finite.
  const auto top = parse_number(d, "1.7976931348623157e308").as_double();
  TEST_ASSERT_TRUE(top.has_value());
  TEST_ASSERT_TRUE(std::isfinite(*top));
  TEST_ASSERT_TRUE(std::fabs(*top - 1.7976931348623157e308) < 1e294);
}

void test_as_double_extreme_values_are_close() {
  struct C {
    std::string_view text;
    double want;
  };
  const C cases[] = {
      {"123456789012345678901234567890"sv, 1.2345678901234568e29},
      {"0.1234567890123456789"sv, 0.1234567890123456789},
      {"1.7976931348623157e308"sv, 1.7976931348623157e308},
      {"2.2250738585072014e-308"sv, 2.2250738585072014e-308},
      {"1e300"sv, 1e300},
      {"1e-300"sv, 1e-300},
      {"-9.87654321e123"sv, -9.87654321e123},
      {"123456789.123456789"sv, 123456789.123456789},
      {"1e23"sv, 1e23},
      {"8.5e-310"sv, 8.5e-310},
  };
  for (const C& c : cases) {
    Document d;
    const auto got = parse_number(d, c.text).as_double();
    TEST_ASSERT_TRUE(got.has_value());
    const double rel = std::fabs((*got - c.want) / c.want);
    if (!(rel < 1e-14)) {
      char m[120];
      std::snprintf(m, sizeof m, "%.*s: got %.17g want %.17g",
                    static_cast<int>(c.text.size()), c.text.data(), *got,
                    c.want);
      TEST_FAIL_MESSAGE(m);
    }
  }
  Document d;
  const auto tiny = parse_number(d, "5e-324").as_double();
  TEST_ASSERT_TRUE(tiny.has_value());
  TEST_ASSERT_TRUE(*tiny >= 0.0 && *tiny < 1e-322);
}

void test_as_float() {
  Document d;
  TEST_ASSERT_EQUAL_FLOAT(21.5f, *parse_number(d, "21.5").as_float());
  TEST_ASSERT_EQUAL_FLOAT(22.0f, *parse_number(d, "22").as_float());
  TEST_ASSERT_EQUAL_FLOAT(0.1f, *parse_number(d, "0.1").as_float());
  TEST_ASSERT_EQUAL_FLOAT(3.4028234e38f,
                          *parse_number(d, "3.4028234e38").as_float());
  TEST_ASSERT_FALSE(parse_number(d, "3.5e38").as_float().has_value());
  TEST_ASSERT_FALSE(parse_number(d, "-3.5e38").as_float().has_value());
  TEST_ASSERT_TRUE(parse_number(d, "1e-60").as_float().has_value());
  TEST_ASSERT_EQUAL_FLOAT(0.0f, *parse_number(d, "1e-60").as_float());
}

// The converter must agree with strtod wherever it promises exactness.
void test_as_double_matches_strtod_in_the_exact_range() {
  Rng rng(0xD0B1E5);
  for (int n = 0; n < 20000; ++n) {
    const unsigned digits = 1 + rng.below(15);
    std::string m;
    for (unsigned i = 0; i < digits; ++i) {
      m += static_cast<char>('0' + rng.below(10));
    }
    if (m[0] == '0' && m.size() > 1) {
      m[0] = static_cast<char>('1' + rng.below(9));
    }
    const unsigned frac = rng.below(digits + 1);
    std::string text = rng.chance(20) ? "-" : "";
    text += m.substr(0, digits - frac);
    if (digits - frac == 0) text += "0";
    if (frac != 0) text += "." + m.substr(digits - frac);
    // Net decimal exponent within +-22.
    const int e = static_cast<int>(rng.below(45)) - 22 + static_cast<int>(frac);
    if (e != 0 && rng.chance(80)) {
      text += (rng.chance(50) ? "e" : "E");
      text += (e < 0 ? "-" : (rng.chance(50) ? "+" : ""));
      text += std::to_string(e < 0 ? -e : e);
    }
    const int net = [&] {
      const size_t p = text.find_first_of("eE");
      const int ex =
          p == std::string::npos ? 0 : std::atoi(text.c_str() + p + 1);
      return ex - static_cast<int>(frac);
    }();
    if (net < -22 || net > 22) continue;
    Exact in(text);
    Document d;
    TEST_ASSERT_TRUE(d.parse(in.view()).ok());
    const auto got = d.root().as_double();
    TEST_ASSERT_TRUE(got.has_value());
    const double want = std::strtod(text.c_str(), nullptr);
    if (*got != want) {
      char msg[160];
      std::snprintf(msg, sizeof msg, "%s: got %.17g want %.17g", text.c_str(),
                    *got, want);
      TEST_FAIL_MESSAGE(msg);
    }
  }
}

void test_as_double_is_close_to_strtod_everywhere() {
  Rng rng(0xFEEDBEEF);
  for (int n = 0; n < 20000; ++n) {
    const unsigned digits = 1 + rng.below(25);
    std::string text = rng.chance(20) ? "-" : "";
    text += static_cast<char>('1' + rng.below(9));
    for (unsigned i = 1; i < digits; ++i) {
      text += static_cast<char>('0' + rng.below(10));
    }
    if (rng.chance(50) && digits > 1) {
      text.insert(text.size() - rng.below(digits - 1) - 1, ".");
    }
    const int e = static_cast<int>(rng.below(600)) - 300;
    text += "e" + std::to_string(e);
    Exact in(text);
    Document d;
    TEST_ASSERT_TRUE(d.parse(in.view()).ok());
    const auto got = d.root().as_double();
    const double want = std::strtod(text.c_str(), nullptr);
    if (std::isinf(want)) {
      TEST_ASSERT_FALSE(got.has_value());
      continue;
    }
    TEST_ASSERT_TRUE(got.has_value());
    if (std::fabs(want) < 1e-300) continue;  // denormals are only approximate
    const double rel = std::fabs((*got - want) / want);
    if (!(rel < 1e-14)) {
      char msg[160];
      std::snprintf(msg, sizeof msg, "%s: got %.17g want %.17g", text.c_str(),
                    *got, want);
      TEST_FAIL_MESSAGE(msg);
    }
  }
}

void test_as_int64_matches_strtoll_for_plain_integers() {
  Rng rng(0x1A2B3C);
  for (int n = 0; n < 20000; ++n) {
    const unsigned digits = 1 + rng.below(20);
    std::string text = rng.chance(40) ? "-" : "";
    text += static_cast<char>('1' + rng.below(9));
    for (unsigned i = 1; i < digits; ++i) {
      text += static_cast<char>('0' + rng.below(10));
    }
    Exact in(text);
    Document d;
    TEST_ASSERT_TRUE(d.parse(in.view()).ok());
    errno = 0;
    const long long want = std::strtoll(text.c_str(), nullptr, 10);
    const bool in_range = errno == 0;
    const auto got = d.root().as_int64();
    TEST_ASSERT_EQUAL(in_range, got.has_value());
    if (in_range) TEST_ASSERT_EQUAL_INT64(want, *got);
  }
}

void run_number_tests() {
  RUN_TEST(test_as_int64_table);
  RUN_TEST(test_as_double_exact_cases);
  RUN_TEST(test_as_double_negative_zero_and_underflow);
  RUN_TEST(test_as_double_overflow_is_nullopt_never_infinity);
  RUN_TEST(test_as_double_extreme_values_are_close);
  RUN_TEST(test_as_float);
  RUN_TEST(test_as_double_matches_strtod_in_the_exact_range);
  RUN_TEST(test_as_double_is_close_to_strtod_everywhere);
  RUN_TEST(test_as_int64_matches_strtoll_for_plain_integers);
}
