#include <unity.h>

#include <cstdint>
#include <memory>
#include <string>

#include "e4m/auth/cookie.hpp"
#include "e4m/auth/ports.hpp"
#include "e4m/auth/session.hpp"

using namespace e4m::auth;

namespace {

const std::string kTok = "0123456789abcdef0123456789abcdef";
const std::string kTok2 = "ffffffffffffffffffffffffffffffff";

std::string parsed(const std::string& header) {
  const auto t = parse_sid(header);
  return t ? std::string(t->view()) : std::string("<none>");
}

void expect_none(const std::string& header, const char* what) {
  TEST_ASSERT_EQUAL_STRING_MESSAGE("<none>", parsed(header).c_str(), what);
}

void test_set_cookie_exact_value() {
  const auto c = build_set_cookie(kTok);
  TEST_ASSERT_TRUE(c.has_value());
  TEST_ASSERT_EQUAL_STRING(
      "sid=0123456789abcdef0123456789abcdef; HttpOnly; SameSite=Strict; Path=/",
      std::string(c->view()).c_str());
}

void test_set_cookie_refuses_anything_but_a_token() {
  const std::string bad[] = {
      "",
      "x",
      kTok.substr(0, 31),
      kTok + "0",
      kTok.substr(0, 31) + "\r",
      kTok.substr(0, 30) + "\r\n",
      kTok.substr(0, 30) + ";a",
      kTok.substr(0, 31) + " ",
      "0123456789ABCDEF0123456789abcdef",
      std::string(32, '\0'),
  };
  for (const std::string& b : bad) {
    TEST_ASSERT_FALSE(build_set_cookie(b).has_value());
  }
}

void test_clear_cookie_expires_it_immediately() {
  const CookieLine c = build_clear_cookie();
  TEST_ASSERT_EQUAL_STRING(
      "sid=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0",
      std::string(c.view()).c_str());
}

void test_set_cookie_round_trips_through_parser() {
  const auto c = build_set_cookie(kTok2);
  TEST_ASSERT_TRUE(c.has_value());
  // The browser echoes name=value back, without the attributes.
  const std::string line(c->view());
  const std::string pair = line.substr(0, line.find(';'));
  TEST_ASSERT_EQUAL_STRING(kTok2.c_str(), parsed(pair).c_str());
}

void test_parse_accepts_common_shapes() {
  const std::string want = kTok;
  const std::string ok[] = {
      "sid=" + kTok,
      "sid=" + kTok + ";",
      "a=b; sid=" + kTok,
      "sid=" + kTok + "; a=b",
      "a=b; sid=" + kTok + "; c=d",
      "a=b;sid=" + kTok + ";c=d",
      "  sid=" + kTok + "  ",
      "\tsid=" + kTok + "\t",
      "a=b;\t sid=" + kTok,
      "sid =" + kTok,
      "sid= " + kTok,
      ";;; sid=" + kTok + " ;;;",
      "a=b=c; sid=" + kTok,
      "junk; sid=" + kTok + "; more junk",
      "a=\xc3\xa4\xff; sid=" + kTok,  // high bytes elsewhere are tolerated
  };
  for (const std::string& h : ok) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE(want.c_str(), parsed(h).c_str(),
                                     h.c_str());
  }
}

void test_parse_rejects_absent_or_malformed_sid() {
  expect_none("", "empty");
  expect_none(";", "semicolon");
  expect_none(";;;;", "semicolons");
  expect_none("sid", "no equals");
  expect_none("sid;", "no equals 2");
  expect_none("sid=", "empty value");
  expect_none("sid= ", "blank value");
  expect_none("=" + kTok, "no name");
  expect_none("a=b", "other cookie only");
  expect_none("xsid=" + kTok, "name suffix");
  expect_none("sidx=" + kTok, "name prefix");
  expect_none("__Host-sid=" + kTok, "prefixed name");
  expect_none("SID=" + kTok, "case differs");
  expect_none("Sid=" + kTok, "case differs 2");
  expect_none("sid=" + kTok.substr(0, 31), "short");
  expect_none("sid=" + kTok + "0", "long");
  expect_none("sid=" + kTok + "=", "extra equals");
  expect_none("sid==" + kTok, "double equals");
  expect_none("sid=\"" + kTok + "\"", "quoted");
  expect_none("sid=" + std::string("0123456789ABCDEF0123456789abcdef"),
              "upper case hex");
  expect_none("sid=" + kTok.substr(0, 31) + "g", "non hex");
  expect_none("sid=" + kTok.substr(0, 16) + " " + kTok.substr(16, 15),
              "inner space");
  expect_none("a=sid=" + kTok, "sid inside another value");
  expect_none("a=\"sid=" + kTok + "\"", "sid inside quoted value");
}

// Cookie tossing: two sid cookies are ambiguous, so none is trusted.
void test_parse_rejects_duplicates() {
  expect_none("sid=" + kTok + "; sid=" + kTok2, "different values");
  expect_none("sid=" + kTok2 + "; sid=" + kTok, "different, reversed");
  expect_none("sid=" + kTok + "; sid=" + kTok, "same value twice");
  expect_none("sid=" + kTok + "; a=b; sid=bad", "valid then invalid");
  expect_none("sid=bad; a=b; sid=" + kTok, "invalid then valid");
  // A bare name is not a cookie pair and does not count as a duplicate.
  TEST_ASSERT_EQUAL_STRING(kTok.c_str(),
                           parsed("sid=" + kTok + "; sid").c_str());
}

void test_parse_rejects_control_characters_anywhere() {
  for (int c = 0; c < 256; ++c) {
    const bool control = (c < 0x20 && c != '\t') || c == 0x7F;
    if (!control) continue;
    const std::string ch(1, static_cast<char>(c));
    expect_none("sid=" + kTok + ch, "after value");
    expect_none(ch + "sid=" + kTok, "before name");
    expect_none("a=b" + ch + "; sid=" + kTok, "inside other cookie");
    expect_none("sid=" + kTok.substr(0, 10) + ch + kTok.substr(10), "inside");
    expect_none("a=b; sid=" + kTok + "; c=" + ch, "trailing cookie");
  }
  expect_none("sid=" + kTok + "\r\nSet-Cookie: x=y", "header split");
}

void test_parse_size_cap() {
  const std::string suffix = "; sid=" + kTok;
  const size_t cap = kMaxCookieHeaderLen;
  // Exactly at the cap with the token last: accepted.
  std::string at_cap = std::string(cap - suffix.size(), 'a') + suffix;
  TEST_ASSERT_EQUAL_UINT32(cap, at_cap.size());
  TEST_ASSERT_EQUAL_STRING(kTok.c_str(), parsed(at_cap).c_str());
  // One byte over: ignored entirely.
  expect_none("a" + at_cap, "cap+1");
  expect_none(std::string(1u << 20, 'a') + suffix, "1 MB");
  expect_none(std::string(1u << 20, ';'), "1 MB of semicolons");
  expect_none("sid=" + kTok + std::string(cap, ' '), "huge trailing blanks");
}

void test_parse_many_cookies_is_linear_and_safe() {
  std::string h;
  for (int i = 0; i < 400; ++i) h += "c" + std::to_string(i) + "=v; ";
  h += "sid=" + kTok;
  TEST_ASSERT_TRUE(h.size() <= kMaxCookieHeaderLen);
  TEST_ASSERT_EQUAL_STRING(kTok.c_str(), parsed(h).c_str());
}

// Heap blocks of exact size: ASan flags any read past the view.
void test_parse_never_reads_past_the_view() {
  const std::string full = "a=b; sid=" + kTok + "; c=d";
  for (size_t len = 0; len <= full.size(); ++len) {
    std::unique_ptr<char[]> buf(new char[len ? len : 1]);
    for (size_t i = 0; i < len; ++i) buf[i] = full[i];
    const auto t = parse_sid(std::string_view(buf.get(), len));
    // A token cut short is invalid; the full token is found once present.
    const bool complete = len >= std::string("a=b; sid=").size() + 32;
    TEST_ASSERT_EQUAL_MESSAGE(complete, t.has_value(), "prefix");
  }
}

// Deterministic junk: never crashes, never yields a malformed token.
void test_parse_random_garbage() {
  constexpr uint64_t kMul = 6364136223846793005ull;
  constexpr uint64_t kAdd = 1442695040888963407ull;
  uint64_t s = 0x1234567;
  for (int n = 0; n < 3000; ++n) {
    std::string h;
    s = s * kMul + kAdd;
    const size_t len = s >> 58;
    for (size_t i = 0; i < len * 4; ++i) {
      s = s * kMul + kAdd;
      static const char alphabet[] =
          "sid=;; \t0123456789abcdefxyz\"\r\n\x01\xff";
      h.push_back(alphabet[(s >> 33) % (sizeof alphabet - 1)]);
    }
    const auto t = parse_sid(h);
    if (t) TEST_ASSERT_TRUE(is_valid_token_format(t->view()));
  }
}

}  // namespace

void run_cookie_tests() {
  RUN_TEST(test_set_cookie_exact_value);
  RUN_TEST(test_set_cookie_refuses_anything_but_a_token);
  RUN_TEST(test_clear_cookie_expires_it_immediately);
  RUN_TEST(test_set_cookie_round_trips_through_parser);
  RUN_TEST(test_parse_accepts_common_shapes);
  RUN_TEST(test_parse_rejects_absent_or_malformed_sid);
  RUN_TEST(test_parse_rejects_duplicates);
  RUN_TEST(test_parse_rejects_control_characters_anywhere);
  RUN_TEST(test_parse_size_cap);
  RUN_TEST(test_parse_many_cookies_is_linear_and_safe);
  RUN_TEST(test_parse_never_reads_past_the_view);
  RUN_TEST(test_parse_random_garbage);
}
