#include <unity.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include "e4m/settings/fixed_string.hpp"
#include "e4m/settings/rules.hpp"

using namespace e4m::settings;

namespace {

constexpr int kOk = -1;

// Keeps embedded NULs: the literal's length, not strlen.
template <size_t N>
std::string sv(const char (&a)[N]) {
  return std::string(a, N - 1);
}

int as_int(const Check& c) { return c ? static_cast<int>(*c) : kOk; }

struct Row {
  std::string in;
  int expect;
};

const int Format = static_cast<int>(ErrorCode::Format);
const int Length = static_cast<int>(ErrorCode::Length);
const int Required = static_cast<int>(ErrorCode::Required);

std::string rep(char c, size_t n) { return std::string(n, c); }

template <size_t N, typename Fn>
void run_table(const Row (&rows)[N], Fn fn) {
  for (const Row& r : rows) {
    char msg[96];
    std::snprintf(msg, sizeof msg, "input '%.40s' (len %zu)",
                  r.in.c_str(), r.in.size());
    TEST_ASSERT_EQUAL_INT_MESSAGE(r.expect, as_int(fn(r.in)), msg);
  }
}

}  // namespace

static void test_fixed_string_basics() {
  FixedString<4> s;
  TEST_ASSERT_TRUE(s.empty());
  TEST_ASSERT_TRUE(s.set("abcd"));
  TEST_ASSERT_EQUAL_UINT32(4, s.size());
  TEST_ASSERT_EQUAL_STRING("abcd", s.c_str());
  TEST_ASSERT_FALSE(s.set("abcde"));
  TEST_ASSERT_EQUAL_STRING("abcd", s.c_str());  // untouched on failure
  TEST_ASSERT_TRUE(s.set("ab"));
  TEST_ASSERT_TRUE(s == FixedString<4>(std::string_view("ab")));
  TEST_ASSERT_TRUE(s.view() == "ab");
}

static void test_fixed_string_keeps_embedded_nul_and_scrubs_tail() {
  FixedString<8> s;
  TEST_ASSERT_TRUE(s.set(sv("a\0b")));
  TEST_ASSERT_EQUAL_UINT32(3, s.size());
  TEST_ASSERT_TRUE(s.set("secret!!"));
  TEST_ASSERT_TRUE(s.set("x"));
  const char* raw = s.c_str();
  for (size_t i = 1; i <= 8; ++i) TEST_ASSERT_EQUAL_CHAR(0, raw[i]);
  s.clear();
  TEST_ASSERT_TRUE(s.empty());
  TEST_ASSERT_EQUAL_CHAR(0, raw[0]);
}

static void test_default_hostname_from_mac() {
  const std::array<uint8_t, 6> a{0x24, 0x0A, 0xC4, 0x0A, 0xF1, 0xB2};
  TEST_ASSERT_EQUAL_STRING("hvac-0af1b2", default_hostname(a).c_str());
  const std::array<uint8_t, 6> b{0, 0, 0, 0x01, 0x0A, 0xFF};
  TEST_ASSERT_EQUAL_STRING("hvac-010aff", default_hostname(b).c_str());
  const Hostname h = default_hostname(a);
  TEST_ASSERT_EQUAL_INT(kOk, as_int(check_hostname(h.view())));
}

static void test_hostname_table() {
  const std::string max = rep('a', 32), over = rep('a', 33);
  const Row rows[] = {
      {"a", kOk},
      {"0", kOk},
      {"hvac-a1b2c3", kOk},
      {"a--b", kOk},
      {"xn--abc", kOk},
      {max, kOk},
      {"", Required},
      {over, Length},
      {rep('a', 4096), Length},
      {"A", Format},
      {"Hvac", Format},
      {"-a", Format},
      {"a-", Format},
      {"-", Format},
      {"a b", Format},
      {" a", Format},
      {"a_b", Format},
      {"a.b", Format},
      {"a/b", Format},
      {"a+", Format},
      {"a#", Format},
      {"$a", Format},
      {"a\n", Format},
      {"\xC3\xA9", Format},
      {"caf\xC3\xA9", Format},
      {sv("a\0b"), Format},
      {sv("\0"), Format},
      {sv("abc\0"), Format},
  };
  run_table(rows, [](std::string_view s) { return check_hostname(s); });
}

static void test_base_topic_table() {
  const Row rows[] = {
      {"e4m/{host}", kOk},
      {"e4m", kOk},
      {"a/b/c", kOk},
      {"home/Living_Room", kOk},
      {"a.b-c", kOk},
      {"{host}", kOk},
      {"x/{host}/y", kOk},
      {rep('a', 64), kOk},
      {"", Required},
      {rep('a', 65), Length},
      {"/a", Format},
      {"a/", Format},
      {"/", Format},
      {"a//b", Format},
      {"a/+", Format},
      {"+/a", Format},
      {"a/#", Format},
      {"$SYS/x", Format},
      {"a/$b", Format},
      {"a b", Format},
      {"a\tb", Format},
      {sv("a\0b"), Format},
      {"\xC3\xA9", Format},
      {"{host", Format},
      {"host}", Format},
      {"{hos}", Format},
      {"{HOST}", Format},
      {"a{b}", Format},
      {"{host}{host}", Format},
      {"a/{host}/{host}", Format},
  };
  run_table(rows, [](std::string_view s) { return check_base_topic(s); });
}

static void test_topic_safe_table_for_discovery_prefix() {
  const Row rows[] = {
      {"homeassistant", kOk},
      {"ha/discovery", kOk},
      {rep('a', 32), kOk},
      {"", Required},
      {rep('a', 33), Length},
      {"{host}", Format},
      {"a/", Format},
      {"/a", Format},
      {"a//b", Format},
      {"a+b", Format},
      {"a#", Format},
      {"$x", Format},
      {"a b", Format},
      {sv("a\0b"), Format},
      {"\xC3\xA9", Format},
  };
  run_table(rows, [](std::string_view s) { return check_topic_safe(s, 32); });
}

static void test_host_table() {
  const Row rows[] = {
      {"", kOk},  // empty is the caller's decision (disables the feature)
      {"broker.local", kOk},
      {"192.168.1.5", kOk},
      {"pool.ntp.org", kOk},
      {"my_host-1", kOk},
      {"A.Example.COM", kOk},
      {rep('a', 64), kOk},
      {rep('a', 65), Length},
      {"a b", Format},
      {"a/b", Format},
      {"a:b", Format},
      {"user@host", Format},
      {"http://x", Format},
      {"a?b", Format},
      {"\xC3\xA9", Format},
      {sv("a\0b"), Format},
      {"a\r\n", Format},
  };
  run_table(rows, [](std::string_view s) { return check_host(s, 64); });
}

static void test_text_table() {
  const Row rows[] = {
      {"", kOk},
      {"plain", kOk},
      {"with space and \xC3\xA9", kOk},
      {rep('x', 32), kOk},
      {rep('x', 33), Length},
      {sv("a\0b"), Format},
      {"a\nb", Format},
      {"a\tb", Format},
      {"a\x7f", Format},
  };
  run_table(rows, [](std::string_view s) { return check_text(s, 32); });
}

static void test_psk_table() {
  const Row rows[] = {
      {"", kOk},  // open network
      {rep('p', 8), kOk},
      {rep('p', 63), kOk},
      {"with space ok", kOk},
      {"p", Length},
      {rep('p', 7), Length},
      {rep('p', 64), Length},
      {rep('p', 4096), Length},
      {sv("passw\0rd1"), Format},
      {"pass\nword1", Format},
      // WPA2 passphrases are printable ASCII; no 64 digit raw keys.
      {" !\"#$%&'()*+~", kOk},
      {"pass\x7f" "word", Format},
      {"caf\xc3\xa9-caf\xc3\xa9", Format},
      {"password\x80", Format},
      {rep('a', 64), Length},
  };
  run_table(rows, [](std::string_view s) { return check_psk(s); });
}

static void test_subscribe_topic_table() {
  const Row rows[] = {
      {"", kOk},  // empty = not set
      {"zigbee2mqtt/Outdoor", kOk},
      {"zigbee2mqtt/Garten Sensor", kOk},  // friendly names have spaces
      {"/leading/slash", kOk},
      {"home/außen/temp", kOk},
      {"a", kOk},
      {rep('a', 64), kOk},
      {rep('a', 65), Length},
      {"a/+/b", Format},
      {"a/#", Format},
      {"#", Format},
      {"$SYS/broker/uptime", Format},
      {"a\tb", Format},
      {sv("a\0b"), Format},
      {"a\x7f", Format},
      {"a//b", Format},
      {"a/", Format},
  };
  run_table(rows, [](const std::string& s) { return check_subscribe_topic(s, 64); });
}

static void test_http_url_table() {
  const Row rows[] = {
      {"", kOk},  // empty = not set
      {"http://10.0.0.5/api/outdoor", kOk},
      {"https://api.example.org/v1/forecast?lat=1&lon=2&current=t", kOk},
      {"http://host", kOk},
      {"https://host:8443/x", kOk},
      {"https://u:p@host/x", kOk},
      {"HTTP://host/", Format},
      {"ftp://host/", Format},
      {"host/path", Format},
      {"http://", Format},
      {"http:///path", Format},
      {"https://?q=1", Format},
      {"http://host/a b", Format},
      {"http://host/\x01", Format},
      {"http://host/\xc3\xa4", Format},
      {"https://" + rep('h', 184), kOk},
      {"https://" + rep('h', 185), Length},
  };
  run_table(rows, [](const std::string& s) { return check_http_url(s, 192); });
}

static void test_json_path_table() {
  const Row rows[] = {
      {"", kOk},  // empty = the payload is a bare number
      {".temperature", kOk},
      {"temperature", kOk},
      {".current.temperature_2m", kOk},
      {".a[0].b", kOk},
      {"[0]", kOk},
      {rep('a', 32), kOk},
      {rep('a', 33), Length},
      {".", Format},
      {"..a", Format},
      {".a[", Format},
      {".a[x]", Format},
      {".a b", Format},
  };
  run_table(rows, [](const std::string& s) { return check_json_path(s, 32); });
}

static void test_expand_base_topic() {
  ExpandedTopic out;
  TEST_ASSERT_TRUE(expand_base_topic("e4m/{host}", "hvac-aabbcc", out));
  TEST_ASSERT_EQUAL_STRING("e4m/hvac-aabbcc", out.c_str());
  TEST_ASSERT_TRUE(expand_base_topic("plain/topic", "h", out));
  TEST_ASSERT_EQUAL_STRING("plain/topic", out.c_str());
  TEST_ASSERT_TRUE(expand_base_topic("{host}", "h", out));
  TEST_ASSERT_EQUAL_STRING("h", out.c_str());
  TEST_ASSERT_TRUE(expand_base_topic("a/{host}/b", "h1", out));
  TEST_ASSERT_EQUAL_STRING("a/h1/b", out.c_str());
}

static void test_expand_worst_case_fits_and_overflow_is_refused() {
  ExpandedTopic out;
  const std::string host = rep('h', kHostnameMax);
  const std::string tmpl = rep('a', kBaseTopicMax - 6) + "{host}";
  TEST_ASSERT_EQUAL_INT(kOk, as_int(check_base_topic(tmpl)));
  TEST_ASSERT_TRUE(expand_base_topic(tmpl, host, out));
  TEST_ASSERT_EQUAL_UINT32(kBaseTopicMax - 6 + kHostnameMax, out.size());
  // Several placeholders (invalid as a setting) must not overflow.
  std::string many;
  for (int i = 0; i < 20; ++i) many += "{host}";
  TEST_ASSERT_FALSE(expand_base_topic(many, host, out));
}

void run_rules_tests() {
  RUN_TEST(test_fixed_string_basics);
  RUN_TEST(test_fixed_string_keeps_embedded_nul_and_scrubs_tail);
  RUN_TEST(test_default_hostname_from_mac);
  RUN_TEST(test_hostname_table);
  RUN_TEST(test_base_topic_table);
  RUN_TEST(test_topic_safe_table_for_discovery_prefix);
  RUN_TEST(test_host_table);
  RUN_TEST(test_text_table);
  RUN_TEST(test_psk_table);
  RUN_TEST(test_subscribe_topic_table);
  RUN_TEST(test_http_url_table);
  RUN_TEST(test_json_path_table);
  RUN_TEST(test_expand_base_topic);
  RUN_TEST(test_expand_worst_case_fits_and_overflow_is_refused);
}
