#include <unity.h>

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "auth_fake_crypto.hpp"
#include "auth_test_util.hpp"
#include "e4m/auth/ports.hpp"
#include "e4m/auth/session.hpp"
#include "e4m/ports.hpp"
#include "fake_clock.hpp"

using namespace e4m::auth;
using namespace e4m::auth::testutil;
using e4m::fakes::FakeClock;
using e4m::auth::fakes::FakeRandom;
using e4m::auth::fakes::ScriptedRandom;

namespace {

// Independent of the production constants on purpose.
constexpr uint64_t kSec = 1000000ull;
constexpr uint64_t kMin = 60 * kSec;
constexpr uint64_t kIdle = 30 * kMin;
constexpr uint64_t kAbs = 12 * 60 * kMin;

struct Fixture {
  FakeClock clock;
  FakeRandom rng{42};
  SessionTable table{rng};
  uint64_t now() const { return clock.now_us(); }

  std::string make() {
    const auto t = table.create(now());
    TEST_ASSERT_TRUE(t.has_value());
    return std::string(t->view());
  }
  bool ok(const std::string& tok) { return table.validate(tok, now()); }
};

void test_token_is_32_lowercase_hex_from_16_random_bytes() {
  FakeClock clock;
  FakeRandom rng(42), mirror(42);
  SessionTable table(rng);
  const auto t = table.create(clock.now_us());
  TEST_ASSERT_TRUE(t.has_value());
  TEST_ASSERT_EQUAL_UINT32(32, t->view().size());
  uint8_t raw[16];
  mirror.fill(raw, 16);
  TEST_ASSERT_EQUAL_STRING(to_hex(raw, 16).c_str(),
                           std::string(t->view()).c_str());
  for (char c : t->view()) {
    TEST_ASSERT_TRUE((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
  }
  TEST_ASSERT_EQUAL_UINT32(16, rng.bytes_requested);
}

void test_tokens_are_unique_and_only_newest_four_survive() {
  Fixture f;
  std::vector<std::string> all;
  std::set<std::string> uniq;
  for (int i = 0; i < 200; ++i) {
    all.push_back(f.make());
    uniq.insert(all.back());
    f.clock.advance_us(kSec);
    TEST_ASSERT_TRUE(f.table.size() <= 4);
  }
  TEST_ASSERT_EQUAL_UINT32(200, uniq.size());
  for (size_t i = 0; i < all.size(); ++i) {
    TEST_ASSERT_EQUAL_MESSAGE(i >= all.size() - 4, f.ok(all[i]), "survivor");
  }
}

void test_validate_basic_and_unknown() {
  Fixture f;
  const std::string a = f.make();
  TEST_ASSERT_TRUE(f.ok(a));
  TEST_ASSERT_FALSE(f.ok(std::string(32, '0')));
  TEST_ASSERT_FALSE(f.ok(std::string(32, 'a')));
}

void test_validate_rejects_malformed_tokens() {
  Fixture f;
  const std::string a = f.make();
  std::string upper = a;
  for (char& c : upper) {
    if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 32);
  }
  const std::string bad[] = {
      "",
      "0",
      a.substr(0, 31),
      a + "0",
      a + "\n",
      a + std::string(1, '\0'),
      std::string(1, '\0') + a.substr(1),
      " " + a.substr(1),
      a.substr(0, 31) + "g",
      a.substr(0, 31) + "G",
      a.substr(0, 31) + "/",
      std::string("\"") + a + "\"",
      std::string(4096, 'a'),
      std::string(33, 'f'),
  };
  for (const std::string& b : bad) TEST_ASSERT_FALSE(f.ok(b));
  // Same digits, upper case: not equal (tokens are lowercase only).
  bool has_letter = false;
  for (char c : a) has_letter |= (c >= 'a' && c <= 'f');
  if (has_letter) TEST_ASSERT_FALSE(f.ok(upper));
  TEST_ASSERT_TRUE(f.ok(a));
}

// Forging by one-character edits never validates.
void test_single_character_edits_never_validate() {
  Fixture f;
  const std::string a = f.make();
  for (size_t pos = 0; pos < 32; ++pos) {
    for (char c : std::string("0123456789abcdef")) {
      if (c == a[pos]) continue;
      std::string forged = a;
      forged[pos] = c;
      TEST_ASSERT_FALSE(f.ok(forged));
    }
  }
}

void test_validate_reads_only_the_given_bytes() {
  Fixture f;
  const std::string a = f.make();
  // Heap blocks of exactly the right size: ASan flags any overread.
  for (size_t len : {size_t{0}, size_t{1}, size_t{31}, size_t{32},
                     size_t{33}}) {
    std::unique_ptr<char[]> buf(new char[len ? len : 1]);
    for (size_t i = 0; i < len; ++i) buf[i] = i < a.size() ? a[i] : '0';
    const std::string_view v(buf.get(), len);
    TEST_ASSERT_EQUAL(len == 32, f.table.validate(v, f.now()));
  }
}

void test_idle_expiry_boundary_and_sliding_window() {
  Fixture f;
  const std::string a = f.make();
  f.clock.advance_us(kIdle - 1);
  TEST_ASSERT_TRUE(f.ok(a));  // touched at t = idle-1
  f.clock.advance_us(kIdle - 1);
  TEST_ASSERT_TRUE(f.ok(a));  // still alive: window slides
  f.clock.advance_us(kIdle);
  TEST_ASSERT_FALSE(f.ok(a));  // exactly idle since last touch
  TEST_ASSERT_EQUAL_UINT32(0, f.table.size());
}

void test_idle_expiry_exact_without_touch() {
  Fixture f;
  const std::string a = f.make();
  f.clock.advance_us(kIdle);
  TEST_ASSERT_FALSE(f.ok(a));
}

void test_absolute_expiry_even_when_active() {
  Fixture f;
  const std::string a = f.make();
  // Touch every 10 minutes for just under 12 hours.
  uint64_t t = 0;
  while (t + 10 * kMin < kAbs) {
    f.clock.advance_us(10 * kMin);
    t += 10 * kMin;
    TEST_ASSERT_TRUE(f.ok(a));
  }
  f.clock.advance_us(kAbs - 1 - t);
  TEST_ASSERT_TRUE(f.ok(a));  // 1 us before 12 h
  f.clock.advance_us(1);
  TEST_ASSERT_FALSE(f.ok(a));  // exactly 12 h
  TEST_ASSERT_EQUAL_UINT32(0, f.table.size());
}

// W-09 class: an old credential must not work again later.
void test_expired_token_is_not_revived_by_later_checks() {
  Fixture f;
  const std::string a = f.make();
  f.clock.advance_us(kIdle);
  TEST_ASSERT_FALSE(f.ok(a));
  // Gone for good: an earlier timestamp must not bring it back.
  TEST_ASSERT_FALSE(f.table.validate(a, 0));
  TEST_ASSERT_EQUAL_UINT32(0, f.table.size());
}

void test_failed_validation_does_not_touch_other_sessions() {
  Fixture f;
  const std::string a = f.make();
  f.clock.advance_us(kIdle - kSec);
  for (int i = 0; i < 50; ++i) TEST_ASSERT_FALSE(f.ok(std::string(32, 'c')));
  f.clock.advance_us(kSec);
  TEST_ASSERT_FALSE(f.ok(a));
}

void test_clock_going_backwards_is_not_an_underflow() {
  Fixture f;
  f.clock.advance_us(10 * kMin);
  const std::string a = f.make();
  TEST_ASSERT_TRUE(f.table.validate(a, 0));
  TEST_ASSERT_TRUE(f.table.validate(a, 5 * kMin));
  TEST_ASSERT_TRUE(f.table.validate(a, 10 * kMin + kIdle - 1));
}

void test_extreme_timestamps() {
  FakeRandom rng(1);
  SessionTable table(rng);
  const uint64_t max = ~0ull;
  const auto t = table.create(max - 5);
  TEST_ASSERT_TRUE(t.has_value());
  const std::string tok(t->view());
  TEST_ASSERT_TRUE(table.validate(tok, max));
  const auto z = table.create(0);
  TEST_ASSERT_TRUE(z.has_value());
  TEST_ASSERT_TRUE(table.validate(std::string(z->view()), 0));
  TEST_ASSERT_FALSE(table.validate(std::string(z->view()), max));
}

void test_alive_does_not_touch_the_idle_timer() {
  Fixture f;
  const std::string a = f.make();
  f.clock.advance_us(kIdle - 1);
  TEST_ASSERT_TRUE(f.table.alive(a, f.now()));
  TEST_ASSERT_TRUE(f.table.alive(a, f.now()));  // repeated asks change nothing
  f.clock.advance_us(1);
  TEST_ASSERT_FALSE(f.table.alive(a, f.now()));  // idle since creation
  // An alive() poll every 15 s for a day never keeps a session open.
  Fixture g;
  const std::string b = g.make();
  uint64_t t = 0;
  while (t + 15 * kSec < kIdle) {
    g.clock.advance_us(15 * kSec);
    t += 15 * kSec;
    TEST_ASSERT_TRUE(g.table.alive(b, g.now()));
  }
  g.clock.advance_us(kIdle - t);
  TEST_ASSERT_FALSE(g.table.alive(b, g.now()));
  TEST_ASSERT_FALSE(g.ok(b));
}

void test_alive_follows_validate_and_the_absolute_limit() {
  Fixture f;
  const std::string a = f.make();
  f.clock.advance_us(kIdle - 1);
  TEST_ASSERT_TRUE(f.ok(a));  // a real request restarts the timer
  f.clock.advance_us(kIdle - 1);
  TEST_ASSERT_TRUE(f.table.alive(a, f.now()));
  Fixture g;
  const std::string b = g.make();
  uint64_t t = 0;
  while (t + 10 * kMin < kAbs) {
    g.clock.advance_us(10 * kMin);
    t += 10 * kMin;
    TEST_ASSERT_TRUE(g.ok(b));
  }
  g.clock.advance_us(kAbs - 1 - t);
  TEST_ASSERT_TRUE(g.table.alive(b, g.now()));
  g.clock.advance_us(1);
  TEST_ASSERT_FALSE(g.table.alive(b, g.now()));
}

void test_alive_is_false_after_revoke_and_for_foreign_tokens() {
  Fixture f;
  const std::string a = f.make(), b = f.make();
  TEST_ASSERT_TRUE(f.table.alive(a, f.now()));
  TEST_ASSERT_TRUE(f.table.revoke(a));
  TEST_ASSERT_FALSE(f.table.alive(a, f.now()));
  TEST_ASSERT_TRUE(f.table.alive(b, f.now()));
  f.table.revoke_all_except("");
  TEST_ASSERT_FALSE(f.table.alive(b, f.now()));
  const char* junk[] = {"", "x", "0123456789abcdef0123456789ABCDEF",
                        "0123456789abcdef0123456789abcde"};
  for (const char* j : junk) TEST_ASSERT_FALSE(f.table.alive(j, f.now()));
}

void test_alive_keeps_lru_order() {
  Fixture f;
  const std::string a = f.make(), b = f.make(), c = f.make(), d = f.make();
  f.clock.advance_us(kSec);
  // Polling the oldest session must not make it the most recently used.
  TEST_ASSERT_TRUE(f.table.alive(a, f.now()));
  const std::string e = f.make();  // evicts the LRU slot: a
  TEST_ASSERT_FALSE(f.table.alive(a, f.now()));
  TEST_ASSERT_TRUE(f.table.alive(b, f.now()));
  TEST_ASSERT_TRUE(f.table.alive(c, f.now()));
  TEST_ASSERT_TRUE(f.table.alive(d, f.now()));
  TEST_ASSERT_TRUE(f.table.alive(e, f.now()));
}

// Clock offsets that matter: 2^32 ms in us (a 32 bit millisecond counter
// would wrap) and 2^63 us (a signed 64 bit microsecond counter would).
constexpr uint64_t kWrapMs32 = (1ull << 32) * 1000ull;
constexpr uint64_t kWrapUs63 = 1ull << 63;

void run_expiry_timeline(uint64_t start) {
  FakeRandom rng(3);
  SessionTable table(rng);
  const auto t = table.create(start);
  const std::string a(t->view());
  TEST_ASSERT_TRUE(table.validate(a, start + kIdle - 1));
  TEST_ASSERT_TRUE(table.alive(a, start + 2 * kIdle - 2));
  TEST_ASSERT_FALSE(table.alive(a, start + 2 * kIdle - 1));
  TEST_ASSERT_FALSE(table.validate(a, start + 2 * kIdle - 1));
  const auto u = table.create(start + 5);
  const std::string b(u->view());
  for (uint64_t at = start + 5; at < start + 5 + kAbs - 10 * kMin;
       at += 10 * kMin) {
    TEST_ASSERT_TRUE(table.validate(b, at));
  }
  TEST_ASSERT_TRUE(table.alive(b, start + 5 + kAbs - 1));
  TEST_ASSERT_FALSE(table.alive(b, start + 5 + kAbs));
}

void test_expiry_timeline_is_the_same_across_clock_boundaries() {
  run_expiry_timeline(0);
  run_expiry_timeline(kWrapMs32 - 5 * kMin);
  run_expiry_timeline(kWrapMs32 - kIdle);
  run_expiry_timeline(kWrapUs63 - 5 * kMin);
  run_expiry_timeline(kWrapUs63 - kAbs / 2);
}

void test_lru_evicts_least_recently_used() {
  Fixture f;
  const std::string a = f.make(), b = f.make(), c = f.make(), d = f.make();
  f.clock.advance_us(kSec);
  TEST_ASSERT_TRUE(f.ok(a));  // a becomes most recent; b is now LRU
  const std::string e = f.make();
  TEST_ASSERT_EQUAL_UINT32(4, f.table.size());
  TEST_ASSERT_FALSE(f.ok(b));
  TEST_ASSERT_TRUE(f.ok(a));
  TEST_ASSERT_TRUE(f.ok(c));
  TEST_ASSERT_TRUE(f.ok(d));
  TEST_ASSERT_TRUE(f.ok(e));
}

// All created in the same microsecond: order falls back to use order.
void test_lru_tie_on_identical_timestamps_evicts_oldest_use() {
  Fixture f;
  const std::string a = f.make(), b = f.make(), c = f.make(), d = f.make();
  const std::string e = f.make();
  TEST_ASSERT_FALSE(f.ok(a));
  TEST_ASSERT_TRUE(f.ok(b));
  TEST_ASSERT_TRUE(f.ok(c));
  TEST_ASSERT_TRUE(f.ok(d));
  TEST_ASSERT_TRUE(f.ok(e));
}

void test_expired_slot_is_reused_before_a_live_session_is_evicted() {
  Fixture f;
  const std::string a = f.make();
  f.clock.advance_us(20 * kMin);
  const std::string b = f.make(), c = f.make(), d = f.make();
  f.clock.advance_us(11 * kMin);  // a idle 31 min, others 11 min
  const std::string e = f.make();
  TEST_ASSERT_FALSE(f.ok(a));
  TEST_ASSERT_TRUE(f.ok(b));
  TEST_ASSERT_TRUE(f.ok(c));
  TEST_ASSERT_TRUE(f.ok(d));
  TEST_ASSERT_TRUE(f.ok(e));
}

void test_revoke() {
  Fixture f;
  const std::string a = f.make(), b = f.make();
  TEST_ASSERT_TRUE(f.table.revoke(a));
  TEST_ASSERT_FALSE(f.table.revoke(a));
  TEST_ASSERT_FALSE(f.ok(a));
  TEST_ASSERT_TRUE(f.ok(b));
  TEST_ASSERT_FALSE(f.table.revoke(""));
  TEST_ASSERT_FALSE(f.table.revoke("not a token"));
  TEST_ASSERT_FALSE(f.table.revoke(std::string(32, '0')));
  TEST_ASSERT_TRUE(f.ok(b));
  // Later sessions never bring a revoked token back.
  for (int i = 0; i < 10; ++i) f.make();
  TEST_ASSERT_FALSE(f.ok(a));
}

void test_revoke_all_except() {
  Fixture f;
  const std::string a = f.make(), b = f.make(), c = f.make(), d = f.make();
  TEST_ASSERT_EQUAL_UINT32(3, f.table.revoke_all_except(c));
  TEST_ASSERT_TRUE(f.ok(c));
  TEST_ASSERT_FALSE(f.ok(a));
  TEST_ASSERT_FALSE(f.ok(b));
  TEST_ASSERT_FALSE(f.ok(d));
  TEST_ASSERT_EQUAL_UINT32(1, f.table.size());
  TEST_ASSERT_EQUAL_UINT32(0, f.table.revoke_all_except(c));
}

// A caller with no valid session keeps nothing alive.
void test_revoke_all_except_unknown_token_revokes_everything() {
  Fixture f;
  const std::string a = f.make(), b = f.make();
  TEST_ASSERT_EQUAL_UINT32(2, f.table.revoke_all_except("garbage"));
  TEST_ASSERT_EQUAL_UINT32(0, f.table.size());
  TEST_ASSERT_FALSE(f.ok(a));
  TEST_ASSERT_FALSE(f.ok(b));
}

void test_revoke_all() {
  Fixture f;
  const std::string a = f.make(), b = f.make();
  TEST_ASSERT_EQUAL_UINT32(2, f.table.revoke_all());
  TEST_ASSERT_FALSE(f.ok(a));
  TEST_ASSERT_FALSE(f.ok(b));
  TEST_ASSERT_EQUAL_UINT32(0, f.table.revoke_all());
  TEST_ASSERT_TRUE(f.table.create(f.now()).has_value());
}

// A stuck generator must not hand two sessions the same token.
void test_stuck_rng_cannot_create_duplicate_tokens() {
  FakeClock clock;
  std::vector<uint8_t> script;
  for (int i = 0; i < 16; ++i) script.push_back(static_cast<uint8_t>(0xA0 + i));
  ScriptedRandom rng(script);
  SessionTable table(rng);
  const auto first = table.create(clock.now_us());
  TEST_ASSERT_TRUE(first.has_value());
  TEST_ASSERT_FALSE(table.create(clock.now_us()).has_value());
  TEST_ASSERT_EQUAL_UINT32(1, table.size());
  TEST_ASSERT_TRUE(table.validate(first->view(), clock.now_us()));
}

void test_token_format_helper() {
  TEST_ASSERT_TRUE(is_valid_token_format("0123456789abcdef0123456789abcdef"));
  TEST_ASSERT_FALSE(is_valid_token_format("0123456789ABCDEF0123456789abcdef"));
  TEST_ASSERT_FALSE(is_valid_token_format("0123456789abcdef0123456789abcde"));
  TEST_ASSERT_FALSE(is_valid_token_format(""));
}

}  // namespace

void run_session_tests() {
  RUN_TEST(test_token_is_32_lowercase_hex_from_16_random_bytes);
  RUN_TEST(test_tokens_are_unique_and_only_newest_four_survive);
  RUN_TEST(test_validate_basic_and_unknown);
  RUN_TEST(test_validate_rejects_malformed_tokens);
  RUN_TEST(test_single_character_edits_never_validate);
  RUN_TEST(test_validate_reads_only_the_given_bytes);
  RUN_TEST(test_idle_expiry_boundary_and_sliding_window);
  RUN_TEST(test_idle_expiry_exact_without_touch);
  RUN_TEST(test_absolute_expiry_even_when_active);
  RUN_TEST(test_expired_token_is_not_revived_by_later_checks);
  RUN_TEST(test_failed_validation_does_not_touch_other_sessions);
  RUN_TEST(test_clock_going_backwards_is_not_an_underflow);
  RUN_TEST(test_extreme_timestamps);
  RUN_TEST(test_alive_does_not_touch_the_idle_timer);
  RUN_TEST(test_alive_follows_validate_and_the_absolute_limit);
  RUN_TEST(test_alive_is_false_after_revoke_and_for_foreign_tokens);
  RUN_TEST(test_alive_keeps_lru_order);
  RUN_TEST(test_expiry_timeline_is_the_same_across_clock_boundaries);
  RUN_TEST(test_lru_evicts_least_recently_used);
  RUN_TEST(test_lru_tie_on_identical_timestamps_evicts_oldest_use);
  RUN_TEST(test_expired_slot_is_reused_before_a_live_session_is_evicted);
  RUN_TEST(test_revoke);
  RUN_TEST(test_revoke_all_except);
  RUN_TEST(test_revoke_all_except_unknown_token_revokes_everything);
  RUN_TEST(test_revoke_all);
  RUN_TEST(test_stuck_rng_cannot_create_duplicate_tokens);
  RUN_TEST(test_token_format_helper);
}
