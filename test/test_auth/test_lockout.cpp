#include <unity.h>

#include <cstdint>
#include <string>

#include "e4m/auth/lockout.hpp"
#include "e4m/auth/ports.hpp"
#include "e4m/ports.hpp"
#include "fake_clock.hpp"

using namespace e4m::auth;
using e4m::fakes::FakeClock;

namespace {

constexpr uint64_t kSec = 1000000ull;

constexpr const char* kSrc = "192.168.1.10";

void fail(LoginGuard& g, uint64_t t) { g.on_failure(kSrc, t); }
void ok(LoginGuard& g) { g.on_success(kSrc); }
LoginCheck check(const LoginGuard& g, uint64_t t) { return g.check(kSrc, t); }

std::string src(int i) { return "10.0.0." + std::to_string(i); }

// `n` failures at time t spread over sources first.., at most 4 each, so no
// source locks and only the shared backstop can.
void spread(LoginGuard& g, int n, uint64_t t, int first = 100) {
  for (int i = 0; i < n; ++i) g.on_failure(src(first + i / 4), t);
}

// Lock length (s) after the n-th consecutive failure; 0 = no lock yet.
// Written out by hand, not derived from the production formula.
uint32_t expected_lock_s(int n) {
  static const uint32_t table[] = {0, 0, 0, 0, 0, 5, 10, 20, 40, 80, 160, 300};
  if (n < 12) return table[n];
  return 300;
}

void test_no_lock_before_five_failures() {
  FakeClock clock;
  LoginGuard g;
  TEST_ASSERT_TRUE(check(g, clock.now_us()).allowed);
  for (int i = 1; i <= 4; ++i) {
    fail(g, clock.now_us());
    const LoginCheck c = check(g, clock.now_us());
    TEST_ASSERT_TRUE(c.allowed);
    TEST_ASSERT_EQUAL_UINT32(0, c.retry_after_s);
  }
}

void test_lock_schedule_doubles_to_300_and_stays() {
  FakeClock clock;
  LoginGuard g;
  for (int n = 1; n <= 20; ++n) {
    const uint32_t lock = expected_lock_s(n);
    fail(g, clock.now_us());
    if (lock == 0) {
      TEST_ASSERT_TRUE(check(g, clock.now_us()).allowed);
      continue;
    }
    LoginCheck c = check(g, clock.now_us());
    TEST_ASSERT_FALSE_MESSAGE(c.allowed, "locked right after failure");
    TEST_ASSERT_EQUAL_UINT32(lock, c.retry_after_s);

    // One microsecond before the end: still locked, 1 s left (rounded up).
    clock.advance_us(lock * kSec - 1);
    c = check(g, clock.now_us());
    TEST_ASSERT_FALSE(c.allowed);
    TEST_ASSERT_EQUAL_UINT32(1, c.retry_after_s);

    clock.advance_us(1);  // lock over: next attempt allowed
    c = check(g, clock.now_us());
    TEST_ASSERT_TRUE(c.allowed);
    TEST_ASSERT_EQUAL_UINT32(0, c.retry_after_s);
  }
}

void test_retry_after_counts_down_rounded_up() {
  FakeClock clock;
  LoginGuard g;
  for (int i = 0; i < 5; ++i) fail(g, clock.now_us());
  struct {
    uint64_t at_us;
    uint32_t want;
  } steps[] = {
      {0, 5},
      {1, 5},
      {kSec - 1, 5},
      {kSec, 4},
      {kSec + 1, 4},
      {4 * kSec, 1},
      {4 * kSec + 500000, 1},
      {5 * kSec - 1, 1},
  };
  for (const auto& s : steps) {
    const LoginCheck c = check(g, s.at_us);
    TEST_ASSERT_FALSE(c.allowed);
    TEST_ASSERT_EQUAL_UINT32(s.want, c.retry_after_s);
  }
  TEST_ASSERT_TRUE(check(g, 5 * kSec).allowed);
}

// A locked attempt that is not even checked cannot be a success: the guard
// never reports "allowed" before the lock has run out.
void test_never_allowed_while_locked() {
  LoginGuard g;
  for (int i = 0; i < 5; ++i) fail(g, 1000);
  for (uint64_t t = 1000; t < 1000 + 5 * kSec; t += 99999) {
    TEST_ASSERT_FALSE(check(g, t).allowed);
    TEST_ASSERT_TRUE(check(g, t).retry_after_s >= 1);
  }
}

void test_success_resets_counter_and_lock() {
  FakeClock clock;
  LoginGuard g;
  for (int i = 0; i < 8; ++i) fail(g, clock.now_us());
  TEST_ASSERT_FALSE(check(g, clock.now_us()).allowed);
  ok(g);
  TEST_ASSERT_TRUE(check(g, clock.now_us()).allowed);
  TEST_ASSERT_EQUAL_UINT32(0, g.failures(kSrc));
  // The schedule restarts from scratch: four more failures do not lock.
  for (int i = 0; i < 4; ++i) fail(g, clock.now_us());
  TEST_ASSERT_TRUE(check(g, clock.now_us()).allowed);
  fail(g, clock.now_us());
  const LoginCheck c = check(g, clock.now_us());
  TEST_ASSERT_FALSE(c.allowed);
  TEST_ASSERT_EQUAL_UINT32(5, c.retry_after_s);
}

void test_failures_must_be_consecutive() {
  LoginGuard g;
  for (int round = 0; round < 50; ++round) {
    for (int i = 0; i < 4; ++i) fail(g, 0);
    TEST_ASSERT_TRUE(check(g, 0).allowed);
    ok(g);
  }
}

// Callers must check() first, but if one verifies anyway and fails, the
// penalty escalates instead of being forgiven.
void test_failure_while_locked_still_escalates() {
  LoginGuard g;
  for (int i = 0; i < 5; ++i) fail(g, 0);
  fail(g, 1 * kSec);  // 6th failure, during the 5 s lock
  const LoginCheck c = check(g, 1 * kSec);
  TEST_ASSERT_FALSE(c.allowed);
  TEST_ASSERT_EQUAL_UINT32(10, c.retry_after_s);
}

void test_cap_holds_for_many_failures() {
  LoginGuard g;
  for (int i = 0; i < 100000; ++i) fail(g, 0);
  const LoginCheck c = check(g, 0);
  TEST_ASSERT_FALSE(c.allowed);
  TEST_ASSERT_EQUAL_UINT32(300, c.retry_after_s);
  TEST_ASSERT_TRUE(check(g, 300 * kSec).allowed);
}

void test_timestamps_at_the_end_of_the_range() {
  const uint64_t max = ~0ull;
  LoginGuard g;
  for (int i = 0; i < 5; ++i) fail(g, max - 1);
  const LoginCheck c = check(g, max - 1);
  TEST_ASSERT_FALSE(c.allowed);  // no wrap-around to "long ago"
  TEST_ASSERT_TRUE(c.retry_after_s >= 1 && c.retry_after_s <= 300);
}

void test_clock_stepping_back_stays_bounded() {
  LoginGuard g;
  for (int i = 0; i < 5; ++i) fail(g, 1000 * kSec);
  const LoginCheck c = check(g, 0);
  TEST_ASSERT_FALSE(c.allowed);
  TEST_ASSERT_EQUAL_UINT32(300, c.retry_after_s);
}

void run_lock_timeline(uint64_t start) {
  FakeClock clock;
  clock.advance_us(start);
  LoginGuard g;
  for (int n = 1; n <= 8; ++n) {
    fail(g, clock.now_us());
    const uint32_t want = expected_lock_s(n);
    const LoginCheck c = check(g, clock.now_us());
    TEST_ASSERT_EQUAL_UINT32(want, c.retry_after_s);
    TEST_ASSERT_EQUAL(want == 0, c.allowed);
    if (want == 0) continue;
    clock.advance_us(want * kSec - 1);
    TEST_ASSERT_FALSE(check(g, clock.now_us()).allowed);
    clock.advance_us(1);
    TEST_ASSERT_TRUE(check(g, clock.now_us()).allowed);
  }
}

// 2^32 ms and 2^63 us in microseconds: where 32 bit ms and signed 64 bit us
// counters wrap. The timeline must match the one from a clock at zero.
void test_lock_timeline_is_the_same_across_clock_boundaries() {
  run_lock_timeline(0);
  run_lock_timeline((1ull << 32) * 1000ull - 20 * kSec);
  run_lock_timeline((1ull << 63) - 20 * kSec);
}

// --- per source ------------------------------------------------------------

void test_one_source_never_locks_another() {
  LoginGuard g;
  for (int i = 0; i < 9; ++i) g.on_failure("a", 0);
  TEST_ASSERT_FALSE(g.check("a", 0).allowed);
  TEST_ASSERT_TRUE(g.check("b", 0).allowed);
  TEST_ASSERT_EQUAL_UINT32(0, g.failures("b"));
  for (int i = 0; i < 4; ++i) g.on_failure("b", 0);
  TEST_ASSERT_TRUE(g.check("b", 0).allowed);
  g.on_failure("b", 0);
  TEST_ASSERT_EQUAL_UINT32(5, g.check("b", 0).retry_after_s);  // its own count
  TEST_ASSERT_EQUAL_UINT32(80, g.check("a", 0).retry_after_s);
}

void test_success_clears_its_source_and_the_global_counter_only() {
  LoginGuard g;
  for (int i = 0; i < 5; ++i) g.on_failure("a", 0);
  for (int i = 0; i < 4; ++i) g.on_failure("b", 0);
  TEST_ASSERT_EQUAL_UINT32(9, g.global_failures());
  g.on_success("b");
  TEST_ASSERT_EQUAL_UINT32(0, g.failures("b"));
  TEST_ASSERT_EQUAL_UINT32(0, g.global_failures());
  TEST_ASSERT_EQUAL_UINT32(5, g.failures("a"));
  TEST_ASSERT_FALSE(g.check("a", 0).allowed);
  g.on_success("never seen");  // harmless
  TEST_ASSERT_EQUAL_UINT32(5, g.failures("a"));
}

void test_unknown_and_overlong_sources() {
  LoginGuard g;
  for (int i = 0; i < 5; ++i) g.on_failure("", 0);  // address unknown
  TEST_ASSERT_FALSE(g.check("", 0).allowed);
  TEST_ASSERT_TRUE(g.check("a", 0).allowed);
  const std::string longest(kSourceMax, 'f');
  for (int i = 0; i < 5; ++i) g.on_failure(longest + "tail", 0);
  TEST_ASSERT_EQUAL_UINT32(5, g.failures(longest));  // cut, never overrun
}

void test_failure_reports_the_locks_it_started() {
  LoginGuard g;
  for (int i = 0; i < 4; ++i) {
    const LockoutEffect e = g.on_failure("a", 0);
    TEST_ASSERT_FALSE(e.source || e.global);
  }
  LockoutEffect e = g.on_failure("a", 0);
  TEST_ASSERT_TRUE(e.source);
  TEST_ASSERT_FALSE(e.global);
  spread(g, 14, 0);
  e = g.on_failure("z", 0);  // the 20th overall, the first of "z"
  TEST_ASSERT_FALSE(e.source);
  TEST_ASSERT_TRUE(e.global);
  e = g.on_failure("a", 0);  // its 6th: no longer counts for everyone
  TEST_ASSERT_TRUE(e.source);
  TEST_ASSERT_FALSE(e.global);
  e = g.on_failure("y", 0);  // another source's first renews the backstop
  TEST_ASSERT_FALSE(e.source);
  TEST_ASSERT_TRUE(e.global);
}

// --- global backstop -------------------------------------------------------

void test_backstop_starts_with_the_twentieth_failure() {
  LoginGuard g;
  spread(g, 19, 0);
  TEST_ASSERT_TRUE(g.check("fresh", 0).allowed);
  TEST_ASSERT_TRUE(g.check(src(104), 0).allowed);
  spread(g, 1, 0, 200);
  const LoginCheck c = g.check("fresh", 0);
  TEST_ASSERT_FALSE(c.allowed);
  TEST_ASSERT_EQUAL_UINT32(5, c.retry_after_s);
  TEST_ASSERT_FALSE(g.check("fresh", 5 * kSec - 1).allowed);
  TEST_ASSERT_TRUE(g.check("fresh", 5 * kSec).allowed);
}

void run_backstop_schedule(uint64_t start) {
  const uint32_t want[] = {5, 10, 20, 40, 60, 60, 60, 60};
  LoginGuard g;
  uint64_t t = start;
  spread(g, 19, t);
  for (int i = 0; i < 8; ++i) {
    g.on_failure(src(i), t);
    const LoginCheck c = g.check("fresh", t);
    TEST_ASSERT_FALSE(c.allowed);
    TEST_ASSERT_EQUAL_UINT32(want[i], c.retry_after_s);
    t += want[i] * kSec - 1;
    TEST_ASSERT_EQUAL_UINT32(1, g.check("fresh", t).retry_after_s);
    t += 1;
    TEST_ASSERT_TRUE(g.check("fresh", t).allowed);
  }
}

void test_backstop_doubles_to_sixty_and_stays() { run_backstop_schedule(0); }

void test_backstop_across_clock_boundaries() {
  run_backstop_schedule((1ull << 32) * 1000ull - 20 * kSec);
  run_backstop_schedule((1ull << 63) - 20 * kSec);
}

void test_backstop_at_the_end_of_the_range_stays_bounded() {
  LoginGuard g;
  spread(g, 40, ~0ull - 1);
  const LoginCheck c = g.check("fresh", ~0ull - 1);
  TEST_ASSERT_FALSE(c.allowed);
  TEST_ASSERT_TRUE(c.retry_after_s >= 1 && c.retry_after_s <= 60);
  const LoginCheck back = g.check("fresh", 0);  // stepped back
  TEST_ASSERT_EQUAL_UINT32(60, back.retry_after_s);
}

void test_any_success_restarts_the_backstop() {
  LoginGuard g;
  spread(g, 19, 0);
  g.on_success("owner");
  spread(g, 19, 0, 150);
  TEST_ASSERT_TRUE(g.check("owner", 0).allowed);
}

void test_retry_after_is_the_longer_of_the_two_locks() {
  LoginGuard g;
  for (int i = 0; i < 12; ++i) g.on_failure("a", 0);  // source: 300 s
  spread(g, 15, 0);  // global: 5 s (five of "a" plus these)
  TEST_ASSERT_EQUAL_UINT32(300, g.check("a", 0).retry_after_s);
  TEST_ASSERT_EQUAL_UINT32(5, g.check("b", 0).retry_after_s);
  LoginGuard h;
  for (int i = 0; i < 5; ++i) h.on_failure("a", 0);  // source: 5 s
  spread(h, 30, 0);                                  // global: 60 s
  TEST_ASSERT_EQUAL_UINT32(60, h.check("a", 0).retry_after_s);
}

// --- what a single source contributes --------------------------------------

// Guesses whenever the guard lets `who` try, until `until`.
int guess_nonstop(LoginGuard& g, const std::string& who, uint64_t until) {
  int guesses = 0;
  for (uint64_t t = 0; t < until; t += kSec) {
    TEST_ASSERT_TRUE_MESSAGE(g.check("owner", t).allowed, "owner locked out");
    if (!g.check(who, t).allowed) continue;
    g.on_failure(who, t);
    ++guesses;
  }
  return guesses;
}

void test_a_persistent_source_never_triggers_the_backstop() {
  LoginGuard g;
  const int guesses = guess_nonstop(g, "pest", 6 * 3600 * kSec);
  TEST_ASSERT_TRUE(guesses > 50);  // far beyond the threshold of 20
  TEST_ASSERT_EQUAL_UINT32(kLockoutThreshold, g.global_failures());
}

void test_only_the_first_five_failures_of_a_source_count_for_everyone() {
  LoginGuard g;
  for (uint32_t n = 1; n <= 100; ++n) {
    g.on_failure("a", 0);
    TEST_ASSERT_EQUAL_UINT32(n < 5 ? n : 5, g.global_failures());
    TEST_ASSERT_TRUE(g.check("fresh", 0).allowed);
  }
  TEST_ASSERT_EQUAL_UINT32(100, g.failures("a"));  // its own count goes on
}

void test_four_rotating_sources_still_reach_the_backstop() {
  LoginGuard three;
  for (int i = 0; i < 300; ++i) three.on_failure(src(i % 3), 0);
  TEST_ASSERT_EQUAL_UINT32(15, three.global_failures());
  TEST_ASSERT_TRUE(three.check("fresh", 0).allowed);

  LoginGuard four;
  for (int i = 0; i < 19; ++i) four.on_failure(src(i % 4), 0);
  TEST_ASSERT_TRUE(four.check("fresh", 0).allowed);
  four.on_failure(src(3), 0);
  TEST_ASSERT_FALSE(four.check("fresh", 0).allowed);
}

void test_a_source_counts_again_after_its_success() {
  LoginGuard g;
  for (int i = 0; i < 12; ++i) g.on_failure("a", 0);
  g.on_success("a");
  TEST_ASSERT_EQUAL_UINT32(0, g.global_failures());
  for (int i = 0; i < 12; ++i) g.on_failure("a", 0);
  TEST_ASSERT_EQUAL_UINT32(5, g.global_failures());
}

void test_a_source_counts_again_once_its_slot_was_recycled() {
  LoginGuard g;
  for (int i = 0; i < 7; ++i) g.on_failure("a", 0);
  const uint64_t later = 3600 * kSec;  // every lock is over
  for (int i = 1; i <= 8; ++i) g.on_failure(src(i), later);
  TEST_ASSERT_EQUAL_UINT32(0, g.failures("a"));
  const uint32_t before = g.global_failures();
  g.on_failure("a", later);
  TEST_ASSERT_EQUAL_UINT32(before + 1, g.global_failures());
}

// --- eviction --------------------------------------------------------------

void test_eviction_takes_the_least_recently_used_unlocked_slot() {
  LoginGuard g;
  for (int i = 0; i < 5; ++i) g.on_failure("locked", 0);  // the oldest
  for (int i = 1; i <= 7; ++i) g.on_failure(src(i), 0);
  g.on_failure(src(1), 0);  // 1 is now newer than 2
  g.on_failure("new", 0);
  TEST_ASSERT_EQUAL_UINT32(5, g.failures("locked"));
  TEST_ASSERT_EQUAL_UINT32(0, g.failures(src(2)));
  TEST_ASSERT_EQUAL_UINT32(2, g.failures(src(1)));
  for (int i = 3; i <= 7; ++i) TEST_ASSERT_EQUAL_UINT32(1, g.failures(src(i)));
  TEST_ASSERT_EQUAL_UINT32(1, g.failures("new"));
}

void test_an_expired_lock_no_longer_protects_a_slot() {
  LoginGuard g;
  for (int i = 0; i < 5; ++i) g.on_failure("was locked", 0);
  for (int i = 1; i <= 7; ++i) g.on_failure(src(i), 0);
  g.on_failure("new", 5 * kSec);
  TEST_ASSERT_EQUAL_UINT32(0, g.failures("was locked"));
  TEST_ASSERT_EQUAL_UINT32(1, g.failures(src(1)));
}

void test_eviction_with_every_slot_locked_takes_the_oldest() {
  LoginGuard g;
  for (int s = 0; s < 8; ++s)
    for (int i = 0; i < 5; ++i) g.on_failure(src(s), 0);
  g.on_failure("new", 0);
  TEST_ASSERT_EQUAL_UINT32(0, g.failures(src(0)));
  for (int s = 1; s < 8; ++s) TEST_ASSERT_EQUAL_UINT32(5, g.failures(src(s)));
  TEST_ASSERT_EQUAL_UINT32(1, g.failures("new"));
}

// An attacker with endless addresses guesses whenever the guard lets him: the
// per source rule never bites, the backstop limits him to one a minute.
void test_rotating_addresses_stay_bounded_by_the_backstop() {
  LoginGuard g;
  int guesses = 0;
  for (uint64_t t = 0; t < 3600 * kSec; t += kSec / 4) {
    const std::string who = src(guesses % 1000);
    if (!g.check(who, t).allowed) continue;
    g.on_failure(who, t);
    ++guesses;
    if (guesses > 200) break;
  }
  // 19 free, then 5+10+20+40 s of ramp and one per 60 s.
  TEST_ASSERT_TRUE_MESSAGE(guesses >= 75 && guesses <= 85,
                           std::to_string(guesses).c_str());
}

// --- physical presence -----------------------------------------------------

void test_clear_forgets_every_lock_and_counter() {
  LoginGuard g;
  for (int i = 0; i < 12; ++i) g.on_failure("a", 0);
  spread(g, 30, 0);
  g.clear();
  TEST_ASSERT_TRUE(g.check("a", 0).allowed);
  TEST_ASSERT_TRUE(g.check("fresh", 0).allowed);
  TEST_ASSERT_EQUAL_UINT32(0, g.failures("a"));
  TEST_ASSERT_EQUAL_UINT32(0, g.global_failures());
  for (int i = 0; i < 4; ++i) g.on_failure("a", 0);
  TEST_ASSERT_TRUE(g.check("a", 0).allowed);
}

}  // namespace

void run_lockout_tests() {
  RUN_TEST(test_no_lock_before_five_failures);
  RUN_TEST(test_lock_schedule_doubles_to_300_and_stays);
  RUN_TEST(test_retry_after_counts_down_rounded_up);
  RUN_TEST(test_never_allowed_while_locked);
  RUN_TEST(test_success_resets_counter_and_lock);
  RUN_TEST(test_failures_must_be_consecutive);
  RUN_TEST(test_failure_while_locked_still_escalates);
  RUN_TEST(test_cap_holds_for_many_failures);
  RUN_TEST(test_timestamps_at_the_end_of_the_range);
  RUN_TEST(test_clock_stepping_back_stays_bounded);
  RUN_TEST(test_lock_timeline_is_the_same_across_clock_boundaries);
  RUN_TEST(test_one_source_never_locks_another);
  RUN_TEST(test_success_clears_its_source_and_the_global_counter_only);
  RUN_TEST(test_unknown_and_overlong_sources);
  RUN_TEST(test_failure_reports_the_locks_it_started);
  RUN_TEST(test_backstop_starts_with_the_twentieth_failure);
  RUN_TEST(test_backstop_doubles_to_sixty_and_stays);
  RUN_TEST(test_backstop_across_clock_boundaries);
  RUN_TEST(test_backstop_at_the_end_of_the_range_stays_bounded);
  RUN_TEST(test_any_success_restarts_the_backstop);
  RUN_TEST(test_retry_after_is_the_longer_of_the_two_locks);
  RUN_TEST(test_a_persistent_source_never_triggers_the_backstop);
  RUN_TEST(test_only_the_first_five_failures_of_a_source_count_for_everyone);
  RUN_TEST(test_four_rotating_sources_still_reach_the_backstop);
  RUN_TEST(test_a_source_counts_again_after_its_success);
  RUN_TEST(test_a_source_counts_again_once_its_slot_was_recycled);
  RUN_TEST(test_eviction_takes_the_least_recently_used_unlocked_slot);
  RUN_TEST(test_an_expired_lock_no_longer_protects_a_slot);
  RUN_TEST(test_eviction_with_every_slot_locked_takes_the_oldest);
  RUN_TEST(test_rotating_addresses_stay_bounded_by_the_backstop);
  RUN_TEST(test_clear_forgets_every_lock_and_counter);
}
