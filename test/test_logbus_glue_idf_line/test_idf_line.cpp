#include <unity.h>

#include <cstring>
#include <string>

#include "e4m/logbus/entry.hpp"
#include "e4m/logbus/idf_line.hpp"

using e4m::logbus::IdfLine;
using e4m::logbus::Level;
using e4m::logbus::parse_idf_line;

namespace {

struct Parsed {
  Level level;
  std::string text;
};

Parsed parse(const std::string& in) {
  std::string buf = in;
  const IdfLine r = parse_idf_line(buf.data(), buf.size());
  return {r.level, std::string(r.text)};
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_plain_line_drops_prefix_and_newline() {
  const Parsed p = parse("I (1234) wifi: connected\n");
  TEST_ASSERT_TRUE(p.level == Level::Info);
  TEST_ASSERT_EQUAL_STRING("wifi: connected", p.text.c_str());
}

void test_level_letters() {
  struct Row {
    char letter;
    Level level;
  };
  const Row rows[] = {{'E', Level::Error}, {'W', Level::Warn},
                      {'I', Level::Info},  {'D', Level::Debug},
                      {'V', Level::Debug}};
  for (const Row& r : rows) {
    const Parsed p = parse(std::string(1, r.letter) + " (7) t: m\n");
    TEST_ASSERT_TRUE(p.level == r.level);
    TEST_ASSERT_EQUAL_STRING("t: m", p.text.c_str());
  }
}

void test_ansi_colours_are_stripped() {
  const Parsed p = parse("\033[0;31mE (5) tag: boom\033[0m\n");
  TEST_ASSERT_TRUE(p.level == Level::Error);
  TEST_ASSERT_EQUAL_STRING("tag: boom", p.text.c_str());
}

void test_ansi_inside_text_is_stripped() {
  const Parsed p = parse("I (5) t: a\033[1;32mb\033[0mc\n");
  TEST_ASSERT_EQUAL_STRING("t: abc", p.text.c_str());
}

void test_truncated_escape_at_end_is_dropped() {
  const Parsed p = parse("I (5) t: x\033[0;3");
  TEST_ASSERT_EQUAL_STRING("t: x", p.text.c_str());
  const Parsed q = parse("I (5) t: x\033[");
  TEST_ASSERT_EQUAL_STRING("t: x", q.text.c_str());
}

void test_bare_escape_becomes_space() {
  const Parsed p = parse("I (5) t: a\033b\n");
  TEST_ASSERT_EQUAL_STRING("t: a b", p.text.c_str());
}

void test_line_without_prefix_is_info_and_kept() {
  const Parsed p = parse("plain text\n");
  TEST_ASSERT_TRUE(p.level == Level::Info);
  TEST_ASSERT_EQUAL_STRING("plain text", p.text.c_str());
}

void test_prefix_lookalikes_are_kept() {
  const char* rows[] = {
      "X (1) t: m",    // unknown level letter
      "I (abc) t: m",  // not a timestamp
      "I () t: m",     // empty timestamp
      "I (12)t: m",    // no space after the parenthesis
      "I (12",         // unterminated
      "I(12) t: m",    // no space before it
  };
  for (const char* row : rows) {
    const Parsed p = parse(row);
    TEST_ASSERT_TRUE(p.level == Level::Info);
    TEST_ASSERT_EQUAL_STRING(row, p.text.c_str());
  }
}

void test_embedded_newlines_and_controls_become_spaces() {
  const Parsed p = parse("W (9) t: a\nb\tc\r\nd\n");
  TEST_ASSERT_TRUE(p.level == Level::Warn);
  TEST_ASSERT_EQUAL_STRING("t: a b c  d", p.text.c_str());
}

void test_crlf_and_repeated_trailing_newlines() {
  const Parsed p = parse("I (1) t: m\r\n\r\n\n");
  TEST_ASSERT_EQUAL_STRING("t: m", p.text.c_str());
}

void test_empty_results() {
  TEST_ASSERT_EQUAL_UINT(0, parse("").text.size());
  TEST_ASSERT_EQUAL_UINT(0, parse("\n").text.size());
  TEST_ASSERT_EQUAL_UINT(0, parse("\033[0m\n").text.size());
  TEST_ASSERT_EQUAL_UINT(0, parse("I (1) \n").text.size());
}

void test_prefix_only_without_text_keeps_level() {
  const Parsed p = parse("E (1) \n");
  TEST_ASSERT_TRUE(p.level == Level::Error);
  TEST_ASSERT_EQUAL_UINT(0, p.text.size());
}

void test_embedded_nul_is_replaced() {
  std::string buf("I (1) t: a\0b\n", 13);
  const IdfLine r = parse_idf_line(buf.data(), buf.size());
  TEST_ASSERT_EQUAL_UINT(6, r.text.size());
  TEST_ASSERT_EQUAL_MEMORY("t: a b", r.text.data(), 6);
}

void test_high_bytes_pass_through() {
  const Parsed p = parse("I (1) t: caf\xC3\xA9\n");
  TEST_ASSERT_EQUAL_STRING("t: caf\xC3\xA9", p.text.c_str());
}

void test_view_stays_inside_the_buffer() {
  char buf[] = "I (42) tag: hello\n";
  const IdfLine r = parse_idf_line(buf, sizeof buf - 1);
  TEST_ASSERT_TRUE(r.text.data() >= buf);
  TEST_ASSERT_TRUE(r.text.data() + r.text.size() <= buf + sizeof buf - 1);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_plain_line_drops_prefix_and_newline);
  RUN_TEST(test_level_letters);
  RUN_TEST(test_ansi_colours_are_stripped);
  RUN_TEST(test_ansi_inside_text_is_stripped);
  RUN_TEST(test_truncated_escape_at_end_is_dropped);
  RUN_TEST(test_bare_escape_becomes_space);
  RUN_TEST(test_line_without_prefix_is_info_and_kept);
  RUN_TEST(test_prefix_lookalikes_are_kept);
  RUN_TEST(test_embedded_newlines_and_controls_become_spaces);
  RUN_TEST(test_crlf_and_repeated_trailing_newlines);
  RUN_TEST(test_empty_results);
  RUN_TEST(test_prefix_only_without_text_keeps_level);
  RUN_TEST(test_embedded_nul_is_replaced);
  RUN_TEST(test_high_bytes_pass_through);
  RUN_TEST(test_view_stays_inside_the_buffer);
  return UNITY_END();
}
