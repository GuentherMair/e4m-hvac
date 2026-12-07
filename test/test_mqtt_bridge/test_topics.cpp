#include <unity.h>

#include <string>
#include <string_view>

#include "e4m/mqtt_bridge/product_topics.hpp"
#include "mqtt_suites.hpp"

using namespace e4m::mqtt_bridge;
using namespace std::literals;

namespace {

void test_default_template_expands_host() {
  Topics t;
  TEST_ASSERT_EQUAL(TopicError::None, t.build("e4m/{host}", "hvac-a1b2c3"));
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3", t.base.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/availability",
                           t.availability.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/hvac/state", t.hvac_state.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/hvac/set", t.hvac_set.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/hvac/result",
                           t.hvac_result.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/hvac/remote_temp",
                           t.hvac_remote_temp.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/env/availability",
                           t.env_availability.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/env/state", t.env_state.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/sys/state", t.sys_state.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/sys/set", t.sys_set.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/debug/log", t.debug_log.c_str());
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3/debug/packets",
                           t.debug_packets.c_str());
}

void test_placeholder_forms() {
  Topics t;
  TEST_ASSERT_EQUAL(TopicError::None, t.build("plain", "x"));
  TEST_ASSERT_EQUAL_STRING("plain", t.base.c_str());
  TEST_ASSERT_EQUAL(TopicError::None, t.build("{host}", "abc"));
  TEST_ASSERT_EQUAL_STRING("abc", t.base.c_str());
  TEST_ASSERT_EQUAL(TopicError::None, t.build("{host}/{host}", "abc"));
  TEST_ASSERT_EQUAL_STRING("abc/abc", t.base.c_str());
  TEST_ASSERT_EQUAL(TopicError::None, t.build("a/b/c/{host}/d", "h1"));
  TEST_ASSERT_EQUAL_STRING("a/b/c/h1/d", t.base.c_str());
}

struct BadTemplate {
  const char* tmpl;
  TopicError expect;
};

void test_hostile_templates_are_rejected() {
  const BadTemplate bad[] = {
      {"", TopicError::Empty},
      {"/e4m/{host}", TopicError::BadSlash},
      {"e4m/{host}/", TopicError::BadSlash},
      {"/", TopicError::BadSlash},
      {"e4m//{host}", TopicError::BadSlash},
      {"e4m/+/x", TopicError::BadChar},
      {"e4m/#", TopicError::BadChar},
      {"#", TopicError::BadChar},
      {"$SYS/{host}", TopicError::BadChar},
      {"e4m/$x", TopicError::BadChar},
      {"e4m/{host", TopicError::BadPlaceholder},
      {"e4m/{hos}", TopicError::BadPlaceholder},
      {"e4m/{HOST}", TopicError::BadPlaceholder},
      {"e4m/{{host}}", TopicError::BadPlaceholder},
      {"e4m/{host}}", TopicError::BadChar},
      {"e4m/}", TopicError::BadChar},
      {"e4m/{}", TopicError::BadPlaceholder},
      {"e4m/a b", TopicError::BadChar},
      {"e4m/\tx", TopicError::BadChar},
      {"e4m/\x7f", TopicError::BadChar},
      {"e4m/\xC3\xA9", TopicError::BadChar},
  };
  for (const BadTemplate& b : bad) {
    Topics t;
    TEST_ASSERT_EQUAL_MESSAGE(b.expect, t.build(b.tmpl, "hvac-x"), b.tmpl);
    TEST_ASSERT_TRUE(t.base.empty());
    TEST_ASSERT_TRUE(t.hvac_state.empty());
  }
}

void test_embedded_nul_in_template_is_rejected() {
  Topics t;
  TEST_ASSERT_EQUAL(TopicError::BadChar, t.build("e4m/\0x"sv, "h"));
  TEST_ASSERT_TRUE(t.availability.empty());
}

void test_template_length_boundaries() {
  Topics t;
  std::string ok(64, 'a');
  TEST_ASSERT_EQUAL(TopicError::None, t.build(ok, "h"));
  TEST_ASSERT_EQUAL(64, t.base.size());
  std::string over(65, 'a');
  TEST_ASSERT_EQUAL(TopicError::TooLong, t.build(over, "h"));
}

void test_expansion_over_bound_is_rejected() {
  Topics t;
  // 9 x {host} = 62 chars, expands to 9 x 32 + 8, far over kMaxBase.
  std::string tmpl;
  for (int i = 0; i < 9; ++i) tmpl += (i ? "/{host}" : "{host}");
  TEST_ASSERT_TRUE(tmpl.size() <= kMaxBaseTemplate);
  std::string host(32, 'h');
  TEST_ASSERT_EQUAL(TopicError::TooLong, t.build(tmpl, host));
  TEST_ASSERT_TRUE(t.base.empty());
}

void test_expansion_at_bound() {
  Topics t;
  // {host}x3 with 31 chars: 3*31 + 2 = 95 <= 96.
  std::string host(31, 'h');
  TEST_ASSERT_EQUAL(TopicError::None, t.build("{host}/{host}/{host}", host));
  TEST_ASSERT_EQUAL(95, t.base.size());
  // one char more per host: 3*32 + 2 = 98 > 96.
  std::string host32(32, 'h');
  TEST_ASSERT_EQUAL(TopicError::TooLong,
                    t.build("{host}/{host}/{host}", host32));
}

void test_longest_base_still_fits_every_topic() {
  Topics t;
  std::string host(32, 'h');
  // 96 chars: 'a/' * 32 + host -> exactly kMaxBase
  std::string tmpl = std::string(64 - 6, 'a') + "{host}";  // 58 + 6 = 64
  TEST_ASSERT_EQUAL(TopicError::None, t.build(tmpl, host));
  TEST_ASSERT_EQUAL(58 + 32, t.base.size());
  TEST_ASSERT_EQUAL_STRING((t.base.view().data()), t.base.c_str());
  TEST_ASSERT_FALSE(t.debug_packets.empty());
  TEST_ASSERT_TRUE(t.debug_packets.size() < kMaxTopic);
}

void test_hostname_rules() {
  Topics t;
  const char* bad[] = {"",       "-a",     "a-",       "a b", "a/b", "a+b",
                       "a#b",    "a{b}",   "ab\xC3\xA9", "a_b", "a.b"};
  for (const char* h : bad) {
    TEST_ASSERT_EQUAL_MESSAGE(TopicError::BadHostname, t.build("e4m/{host}", h),
                              h);
  }
  TEST_ASSERT_EQUAL(TopicError::BadHostname,
                    t.build("e4m/{host}", std::string(33, 'a')));
  TEST_ASSERT_EQUAL(TopicError::None, t.build("e4m/{host}", std::string(32, 'a')));
  TEST_ASSERT_EQUAL(TopicError::None, t.build("e4m/{host}", "a"));
  TEST_ASSERT_EQUAL(TopicError::None, t.build("e4m/{host}", "A-1-z"));
  // A hostname cannot smuggle extra levels or wildcards into a template.
  TEST_ASSERT_EQUAL(TopicError::BadHostname, t.build("e4m/{host}", "x/y"));
}

void test_hostname_checked_even_without_placeholder() {
  Topics t;
  TEST_ASSERT_EQUAL(TopicError::BadHostname, t.build("fixed", "bad host"));
}

void test_fixed_text_bounds() {
  FixedText<4> f;
  TEST_ASSERT_TRUE(f.assign("abcd"));
  TEST_ASSERT_EQUAL_STRING("abcd", f.c_str());
  TEST_ASSERT_FALSE(f.append("e"));
  TEST_ASSERT_TRUE(f.empty());
  TEST_ASSERT_FALSE(f.assign("abcde"));
  TEST_ASSERT_TRUE(f.empty());
  TEST_ASSERT_TRUE(f.assign(""));
}

void test_check_topic_path_boundaries() {
  TEST_ASSERT_EQUAL(TopicError::None, check_topic_path("a", 1));
  TEST_ASSERT_EQUAL(TopicError::TooLong, check_topic_path("ab", 1));
  TEST_ASSERT_EQUAL(TopicError::Empty, check_topic_path("", 5));
  TEST_ASSERT_EQUAL(TopicError::None, check_topic_path("homeassistant", 32));
  TEST_ASSERT_EQUAL(TopicError::BadSlash, check_topic_path("a/", 5));
}

}  // namespace

void run_topic_tests() {
  RUN_TEST(test_default_template_expands_host);
  RUN_TEST(test_placeholder_forms);
  RUN_TEST(test_hostile_templates_are_rejected);
  RUN_TEST(test_embedded_nul_in_template_is_rejected);
  RUN_TEST(test_template_length_boundaries);
  RUN_TEST(test_expansion_over_bound_is_rejected);
  RUN_TEST(test_expansion_at_bound);
  RUN_TEST(test_longest_base_still_fits_every_topic);
  RUN_TEST(test_hostname_rules);
  RUN_TEST(test_hostname_checked_even_without_placeholder);
  RUN_TEST(test_fixed_text_bounds);
  RUN_TEST(test_check_topic_path_boundaries);
}
