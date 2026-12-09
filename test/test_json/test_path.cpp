#include <unity.h>

#include <cmath>
#include <string>

#include "e4m/json/json.hpp"
#include "e4m/json/path.hpp"
#include "test_util.hpp"

using namespace e4m::json;

namespace {

const char kDoc[] =
    "{\"temperature\":3.2,\"current\":{\"temperature_2m\":-4.5,\"n\":null},"
    "\"a\":[10,[20,21],{\"v\":30}],\"data\":[{\"v\":1},{\"v\":2}],"
    "\"ab\":7,\"x-y\":8,\"k$\":9}";

void expect_num(double want, double got, const char* what) {
  TEST_ASSERT_TRUE_MESSAGE(std::fabs(want - got) < 1e-9, what);
}

double number_at(const Document& d, std::string_view path, bool* found) {
  const Value v = find_path(d.root(), path);
  *found = v.is_number();
  return v.as_double().value_or(0.0);
}

struct Row {
  const char* path;
  bool found;
  double want;
};

void test_paths_that_resolve() {
  const Row rows[] = {
      {".temperature", true, 3.2},
      {"temperature", true, 3.2},
      {".current.temperature_2m", true, -4.5},
      {"current.temperature_2m", true, -4.5},
      {".a[0]", true, 10},
      {".a[1][1]", true, 21},
      {".a[2].v", true, 30},
      {".data[1].v", true, 2},
      {"data[0].v", true, 1},
      {".x-y", true, 8},
      {".k$", true, 9},
      {".ab", true, 7},
  };
  Exact in(kDoc);
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view()).ok());
  for (const Row& r : rows) {
    bool found = false;
    const double got = number_at(d, r.path, &found);
    TEST_ASSERT_TRUE_MESSAGE(found, r.path);
    expect_num(r.want, got, r.path);
  }
}

void test_paths_that_do_not_resolve() {
  const char* const missing[] = {
      ".nope",           ".current.nope",    ".temperature.x",
      ".a[3]",           ".a[1][2]",         ".a.v",
      ".current[0]",     ".data[2].v",       ".data[0].w",
      ".current.n",      ".a[99999999999999999999]",
  };
  Exact in(kDoc);
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view()).ok());
  for (const char* p : missing) {
    bool found = true;
    number_at(d, p, &found);
    TEST_ASSERT_FALSE_MESSAGE(found, p);
  }
}

void test_malformed_paths_are_missing() {
  const char* const bad[] = {
      ".",       "..a",    ".a.",   "a..b",  ".a[",    ".a[]",  ".a[x]",
      ".a]",     ".a[0",   ".a[-1]", ".a[1.5]", ".a[0]b", "[", "]", ".[0]x",
      ".a[ 0]",  ".a[0 ]", "a b",
  };
  Exact in(kDoc);
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view()).ok());
  for (const char* p : bad) {
    TEST_ASSERT_FALSE_MESSAGE(find_path(d.root(), p).valid(), p);
    TEST_ASSERT_FALSE_MESSAGE(path_valid(p), p);
  }
}

void test_empty_path_is_the_root() {
  Exact in("42");
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view()).ok());
  const Value v = find_path(d.root(), "");
  TEST_ASSERT_TRUE(v.is_number());
  expect_num(42.0, v.as_double().value_or(0), "root number");
  TEST_ASSERT_TRUE(path_valid(""));
}

void test_a_root_array_takes_an_index() {
  Exact in("[5,{\"t\":6}]");
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view()).ok());
  expect_num(5.0, find_path(d.root(), "[0]").as_double().value_or(0), "[0]");
  expect_num(6.0, find_path(d.root(), "[1].t").as_double().value_or(0), "[1].t");
  TEST_ASSERT_FALSE(find_path(d.root(), ".t").valid());
}

void test_escaped_keys_are_decoded_before_comparing() {
  Exact in("{\"a\\u0062\":11}");
  Document d;
  TEST_ASSERT_TRUE(d.parse(in.view()).ok());
  expect_num(11.0, find_path(d.root(), ".ab").as_double().value_or(0), "escaped");
}

void test_a_missing_root_stays_missing() {
  TEST_ASSERT_FALSE(find_path(Value(), ".a").valid());
  TEST_ASSERT_FALSE(find_path(Value(), "").valid());
}

void test_path_valid_accepts_the_documented_shapes() {
  for (const char* p : {".temperature", "temperature", ".a.b.c", ".a[0]",
                        "[0]", ".a[0][1].b", ".current.temperature_2m",
                        ".x-y", ".A_1"}) {
    TEST_ASSERT_TRUE_MESSAGE(path_valid(p), p);
  }
  // Control characters and non-ASCII bytes never belong in a path.
  TEST_ASSERT_FALSE(path_valid(".a\tb"));
  TEST_ASSERT_FALSE(path_valid(".a\x7f"));
  TEST_ASSERT_FALSE(path_valid(".\xc3\xa4"));
}

}  // namespace

void run_path_tests() {
  RUN_TEST(test_paths_that_resolve);
  RUN_TEST(test_paths_that_do_not_resolve);
  RUN_TEST(test_malformed_paths_are_missing);
  RUN_TEST(test_empty_path_is_the_root);
  RUN_TEST(test_a_root_array_takes_an_index);
  RUN_TEST(test_escaped_keys_are_decoded_before_comparing);
  RUN_TEST(test_a_missing_root_stays_missing);
  RUN_TEST(test_path_valid_accepts_the_documented_shapes);
}
