#include <unity.h>

#include <cstddef>
#include <string>
#include <vector>

#include "e4m/logbus/bus.hpp"
#include "e4m/logbus/redact.hpp"

using e4m::logbus::prepare_line;
using e4m::logbus::redact;

namespace {

// Exact-size heap copy so ASan sees any out-of-bounds access.
std::string redacted(const std::string& in) {
  std::vector<char> buf(in.begin(), in.end());
  redact(buf.data(), buf.size());
  return std::string(buf.begin(), buf.end());
}

std::string stars(std::size_t n) { return std::string(n, '*'); }

struct Case {
  const char* in;
  std::string out;
};

const Case kCases[] = {
    // key=value, case-insensitive, whole-key segments
    {"password=hunter2", "password=*******"},
    {"PASSWORD=hunter2", "PASSWORD=*******"},
    {"wifi_psk=abc", "wifi_psk=***"},
    {"PSK=abc", "PSK=***"},
    {"Passwd=ab", "Passwd=**"},
    {"pass=1", "pass=*"},
    {"mqtt-secret=xy", "mqtt-secret=**"},
    {"api_key=xyz&user=bob", "api_key=***&user=bob"},
    {"user=bob&password=p&x=1", "user=bob&password=*&x=1"},
    {"pass=1 pass=22", "pass=* pass=**"},
    {"key=ab,cd", "key=**,cd"},
    {"sid=abcd", "sid=****"},
    {"token=a\"b", "token=*\"b"},
    {"password=abc\tnext", "password=***\tnext"},
    // key: value
    {"token: abc123", "token: ******"},
    {"password:  x y", "password:  * y"},
    // JSON, quoted values may contain spaces and escaped quotes
    {"{\"password\":\"abc\",\"id\":1}", "{\"password\":\"***\",\"id\":1}"},
    {"\"password\": \"my secret\", \"x\":2", "\"password\": \"" + stars(9) + "\", \"x\":2"},
    {"\"password\":\"a\\\"b\"", "\"password\":\"****\""},
    {"\"token\":\"\"", "\"token\":\"\""},
    // empty values and keys without a value
    {"password=", "password="},
    {"password=&x=1", "password=&x=1"},
    {"password:", "password:"},
    {"password", "password"},
    {"\"password\"", "\"password\""},
    {"password=\"", "password=\""},
    // unterminated quote masks to end of line
    {"password=\"unterminated", "password=\"" + stars(12)},
    // headers mask to end of line
    {"Authorization: Basic dXNlcjpwYXNz, extra", "Authorization: " + stars(25)},
    {"Cookie: sid=abc; theme=dark", "Cookie: " + stars(19)},
    {"Set-Cookie: sid=x; Path=/", "Set-Cookie: " + stars(13)},
    {"Authorization:", "Authorization:"},
    // whole-key matching: no false positives
    {"monkey=1", "monkey=1"},
    {"turkey=2", "turkey=2"},
    {"keyboard=x", "keyboard=x"},
    {"passenger=ann", "passenger=ann"},
    {"tokenizer=fast", "tokenizer=fast"},
    {"hello world 123", "hello world 123"},
    {"session_id=7", "session_id=7"},
    {"user=pass", "user=pass"},
    {"ip=10.0.0.1 port=80", "ip=10.0.0.1 port=80"},
    // non-secret value containing a secret-looking word stays
    {"name=secret_agent", "name=secret_agent"},
    // '.' and '/' belong to a key and separate its segments
    {"password.value=hunter2", "password.value=*******"},
    {"psk.new=hunter2", "psk.new=*******"},
    {"token/x=abc", "token/x=***"},
    {"mqtt.password=hunter2", "mqtt.password=*******"},
    {"mqtt/password: hunter2", "mqtt/password: *******"},
    {"a.b.TOKEN.c=xy z", "a.b.TOKEN.c=** z"},
    {"wifi.psk_new=abc", "wifi.psk_new=***"},
    {"e4m/h/secret/set: xy", "e4m/h/secret/set: **"},
    {"pass.=x", "pass.=*"},
    {"/key=x", "/key=*"},
    {"{\"psk.new\":\"abc\"}", "{\"psk.new\":\"***\"}"},
    {"password=a.b/c.d next", "password=******* next"},
    {"req.authorization: Basic dXNl", "req.authorization: " + stars(10)},
    {"http/set-cookie: a=1; b=2", "http/set-cookie: " + stars(8)},
    {"url=http://h/x?token=abc&n=1", "url=http://h/x?token=***&n=1"},
    // ordinary dotted and slashed text stays
    {"version=1.2.3-rc.1", "version=1.2.3-rc.1"},
    {"fw 0.1.0-dev: ok", "fw 0.1.0-dev: ok"},
    {"ip 192.168.1.20: up", "ip 192.168.1.20: up"},
    {"broker=mqtt://10.0.0.2:1883", "broker=mqtt://10.0.0.2:1883"},
    {"GET http://host.local/api/state?x=1",
     "GET http://host.local/api/state?x=1"},
    {"topic e4m/hvac-a1b2c3/hvac/set: 12 B",
     "topic e4m/hvac-a1b2c3/hvac/set: 12 B"},
    {"path=/static/monkey.js", "path=/static/monkey.js"},
    {"a/monkey=1 turkey.x=2", "a/monkey=1 turkey.x=2"},
    {"keyboard.layout=de", "keyboard.layout=de"},
    {"sidebar/width=3", "sidebar/width=3"},
    {"task/stack: 100", "task/stack: 100"},
    {"Wrong password. Retry: 5", "Wrong password. Retry: 5"},
    {"bad token/key. now", "bad token/key. now"},
};

}  // namespace

void test_table_redaction() {
  for (const Case& k : kCases) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE(k.out.c_str(), redacted(k.in).c_str(),
                                     k.in);
  }
}

void test_redaction_is_idempotent() {
  for (const Case& k : kCases) {
    const std::string once = redacted(k.in);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(once.c_str(), redacted(once).c_str(),
                                     k.in);
  }
}

void test_keeps_length_and_non_secret_text() {
  const std::string in = "password=abcdef user=bob";
  const std::string out = redacted(in);
  TEST_ASSERT_EQUAL_UINT(in.size(), out.size());
  TEST_ASSERT_EQUAL_STRING("password=****** user=bob", out.c_str());
}

void test_every_prefix_is_memory_safe() {
  const std::string full =
      "Cookie: x password=\"a\\\"b\" token:c&key=d \"sid\": \"e\" "
      "Authorization: Basic";
  for (std::size_t n = 0; n <= full.size(); ++n) {
    std::vector<char> buf(full.begin(), full.begin() + n);
    redact(buf.data(), buf.size());
    TEST_ASSERT_EQUAL_UINT(n, buf.size());
  }
}

void test_one_byte_and_empty_buffers() {
  char one[1] = {'='};
  redact(one, 1);
  TEST_ASSERT_EQUAL_CHAR('=', one[0]);
  char p[1] = {'p'};
  redact(p, 1);
  TEST_ASSERT_EQUAL_CHAR('p', p[0]);
  redact(nullptr, 0);
}

void test_non_ascii_bytes_are_values() {
  const std::string in = "password=\xC3\xA4\xFF";
  TEST_ASSERT_EQUAL_STRING("password=***", redacted(in).c_str());
}

void test_very_long_line() {
  const std::string in = "password=" + std::string(20000, 'x');
  const std::string out = redacted(in);
  TEST_ASSERT_EQUAL_UINT(in.size(), out.size());
  TEST_ASSERT_EQUAL_STRING(("password=" + stars(20000)).c_str(), out.c_str());
}

// Deterministic LCG over a hostile alphabet: checks bounds and idempotence.
void test_random_hostile_lines() {
  const char alphabet[] = "pasword=:\"&, \t_-./keySIDtoken\\";
  const std::size_t alpha_len = sizeof alphabet - 1;
  uint32_t state = 12345;
  for (int round = 0; round < 3000; ++round) {
    std::string in;
    const std::size_t len = round % 61;
    for (std::size_t i = 0; i < len; ++i) {
      state = state * 1664525u + 1013904223u;
      in.push_back(alphabet[(state >> 16) % alpha_len]);
    }
    const std::string once = redacted(in);
    TEST_ASSERT_EQUAL_UINT(in.size(), once.size());
    TEST_ASSERT_EQUAL_STRING_MESSAGE(once.c_str(), redacted(once).c_str(),
                                     in.c_str());
  }
}

void test_prepare_line_truncates_then_redacts() {
  char out[e4m::logbus::kMaxLineChars];
  const std::string in = "password=" + std::string(200, 'x');
  const std::size_t n = prepare_line(in, out);
  TEST_ASSERT_EQUAL_UINT(160, n);
  TEST_ASSERT_EQUAL_MEMORY(("password=" + stars(151)).data(), out, 160);
}

void test_prepare_line_is_idempotent() {
  char a[e4m::logbus::kMaxLineChars];
  char b[e4m::logbus::kMaxLineChars];
  const std::string in = "token=" + std::string(300, 'y');
  const std::size_t na = prepare_line(in, a);
  const std::size_t nb = prepare_line(std::string_view(a, na), b);
  TEST_ASSERT_EQUAL_UINT(na, nb);
  TEST_ASSERT_EQUAL_MEMORY(a, b, na);
}

void run_redact_tests() {
  RUN_TEST(test_table_redaction);
  RUN_TEST(test_redaction_is_idempotent);
  RUN_TEST(test_keeps_length_and_non_secret_text);
  RUN_TEST(test_every_prefix_is_memory_safe);
  RUN_TEST(test_one_byte_and_empty_buffers);
  RUN_TEST(test_non_ascii_bytes_are_values);
  RUN_TEST(test_very_long_line);
  RUN_TEST(test_random_hostile_lines);
  RUN_TEST(test_prepare_line_truncates_then_redacts);
  RUN_TEST(test_prepare_line_is_idempotent);
}
