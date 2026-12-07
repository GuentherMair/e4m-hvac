#include <unity.h>

#include <cstdint>
#include <vector>

#include "api_suites.hpp"
#include "e4m/api/request_guard.hpp"
#include "e4m/ports.hpp"
#include "fake_clock.hpp"

using namespace e4m;
using namespace e4m::api;

namespace {

constexpr uint64_t kSec = 1'000'000;
// Clock offsets where a 32 bit millisecond or a signed 64 bit microsecond
// counter wraps; every scenario must behave as at zero.
const uint64_t kOffsets[] = {0, (1ull << 32) * 1000ull - 3 * kSec,
                             (1ull << 63) - 3 * kSec};

void test_constants_are_the_documented_budgets() {
  TEST_ASSERT_EQUAL_UINT64(5 * kSec, kRequestBudgetUs);
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, kBodyBudgetUs);
  TEST_ASSERT_EQUAL_UINT32(1024, kSendSliceBytes);
  TEST_ASSERT_TRUE(kBodyBudgetUs < kRequestBudgetUs);
  TEST_ASSERT_EQUAL_UINT64(1 * kSec, kPublicBodyBudgetUs);
  TEST_ASSERT_EQUAL_UINT64(300'000, kCloseDrainUs);
}

void test_deadline_reports_what_is_left() {
  for (uint64_t base : kOffsets) {
    Deadline d;
    d.start(base, kPublicBodyBudgetUs);
    TEST_ASSERT_EQUAL_UINT64(kPublicBodyBudgetUs, d.left_us(base));
    TEST_ASSERT_EQUAL_UINT64(1, d.left_us(base + kPublicBodyBudgetUs - 1));
    TEST_ASSERT_EQUAL_UINT64(0, d.left_us(base + kPublicBodyBudgetUs));
    TEST_ASSERT_EQUAL_UINT64(0, d.left_us(base + 10 * kSec));
  }
}

// The socket receive timeout of a body read: never past the deadline, and
// never zero, which a socket takes as "wait forever".
void test_receive_wait_stays_inside_the_deadline() {
  TEST_ASSERT_EQUAL_UINT64(2 * kSec, recv_wait_us(3 * kSec));
  TEST_ASSERT_EQUAL_UINT64(2 * kSec, recv_wait_us(2 * kSec));
  TEST_ASSERT_EQUAL_UINT64(700'000, recv_wait_us(700'000));
  TEST_ASSERT_EQUAL_UINT64(10'000, recv_wait_us(10'000));
  TEST_ASSERT_EQUAL_UINT64(10'000, recv_wait_us(1));
  TEST_ASSERT_EQUAL_UINT64(10'000, recv_wait_us(0));
}

// A drip below the old 2 s receive timeout cannot stretch a public body.
void test_a_public_body_is_given_up_after_one_second() {
  for (uint64_t base : kOffsets) {
    Deadline d;
    d.start(base, kPublicBodyBudgetUs);
    uint64_t t = base;
    while (!d.expired(t)) t += recv_wait_us(d.left_us(t));  // each times out
    TEST_ASSERT_TRUE(t - base <= kPublicBodyBudgetUs + 10'000);
  }
}

void test_send_slice_boundaries() {
  TEST_ASSERT_EQUAL_UINT32(0, send_slice(0));
  TEST_ASSERT_EQUAL_UINT32(1, send_slice(1));
  TEST_ASSERT_EQUAL_UINT32(1023, send_slice(1023));
  TEST_ASSERT_EQUAL_UINT32(1024, send_slice(1024));
  TEST_ASSERT_EQUAL_UINT32(1024, send_slice(1025));
  TEST_ASSERT_EQUAL_UINT32(1024, send_slice(SIZE_MAX));
}

void test_deadline_expires_exactly_at_the_budget() {
  for (uint64_t base : kOffsets) {
    Deadline d;
    d.start(base, kBodyBudgetUs);
    TEST_ASSERT_FALSE(d.expired(base));
    TEST_ASSERT_FALSE(d.expired(base + kBodyBudgetUs - 1));
    TEST_ASSERT_TRUE(d.expired(base + kBodyBudgetUs));
    TEST_ASSERT_TRUE(d.expired(base + 10 * kSec));
  }
}

void test_deadline_ignores_a_clock_that_steps_back() {
  Deadline d;
  d.start(100 * kSec, kBodyBudgetUs);
  TEST_ASSERT_FALSE(d.expired(0));
  TEST_ASSERT_FALSE(d.expired(99 * kSec));
}

// A body that drips one byte per 1.9 s (below the 2 s receive timeout, so the
// socket never times out) must still hit the total deadline.
void test_body_drip_hits_the_total_deadline() {
  for (uint64_t base : kOffsets) {
    fakes::FakeClock clock;
    clock.advance_us(base);
    Deadline d;
    d.start(clock.now_us(), kBodyBudgetUs);
    int bytes = 0;
    while (!d.expired(clock.now_us())) {
      clock.advance_us(1'900'000);
      ++bytes;
      TEST_ASSERT_TRUE(bytes < 10);
    }
    TEST_ASSERT_EQUAL_INT(2, bytes);  // gave up after about 3.8 s
  }
}

void test_rate_guard_accepts_a_steady_upload() {
  for (uint64_t base : kOffsets) {
    RateGuard g;
    g.start(base);
    uint64_t t = base;
    for (int i = 0; i < 600; ++i) {  // 100 KB/s for a minute
      t += 100'000;
      g.add(10'000);
      TEST_ASSERT_TRUE(g.ok(t));
    }
  }
}

void test_rate_guard_cuts_a_byte_drip_after_one_window() {
  for (uint64_t base : kOffsets) {
    RateGuard g;
    g.start(base);
    uint64_t t = base;
    bool cut = false;
    int steps = 0;
    while (!cut) {
      t += 1'900'000;  // one byte just inside the receive timeout
      g.add(1);
      cut = !g.ok(t);
      TEST_ASSERT_TRUE(++steps <= 4);
    }
    TEST_ASSERT_TRUE(elapsed_us(t, base) <= kOtaWindowUs + 2 * kSec);
  }
}

void test_rate_guard_cuts_a_stall_that_follows_a_fast_start() {
  RateGuard g;
  g.start(0);
  g.add(300'000);
  TEST_ASSERT_TRUE(g.ok(1 * kSec));
  TEST_ASSERT_TRUE(g.ok(kOtaWindowUs - 1));
  TEST_ASSERT_TRUE(g.ok(kOtaWindowUs));  // first window was fine
  // Nothing arrives in the second window.
  TEST_ASSERT_TRUE(g.ok(kOtaWindowUs + 2 * kSec));
  TEST_ASSERT_TRUE(g.ok(2 * kOtaWindowUs - 1));
  TEST_ASSERT_FALSE(g.ok(2 * kOtaWindowUs));
}

void test_rate_guard_window_minimum_boundary() {
  for (size_t bytes : {kOtaWindowMinBytes - 1, kOtaWindowMinBytes}) {
    RateGuard g;
    g.start(0);
    g.add(bytes);
    TEST_ASSERT_TRUE(g.ok(kOtaWindowUs - 1));
    TEST_ASSERT_EQUAL(bytes >= kOtaWindowMinBytes, g.ok(kOtaWindowUs));
  }
}

void test_rate_guard_bytes_do_not_carry_over_between_windows() {
  RateGuard g;
  g.start(0);
  g.add(1'000'000);
  TEST_ASSERT_TRUE(g.ok(kOtaWindowUs));
  g.add(kOtaWindowMinBytes - 1);
  TEST_ASSERT_FALSE(g.ok(2 * kOtaWindowUs));
}

// ---------------------------------------------------------- RequestWatch

void test_a_request_over_budget_is_reported_once() {
  for (uint64_t base : kOffsets) {
    RequestWatch w;
    w.activity(7, base);
    TEST_ASSERT_FALSE(w.over_budget(7, base + kRequestBudgetUs - 1));
    // One socket operation every 1.9 s keeps the request "fresh".
    uint64_t t = base;
    while (t + 1'900'000 < base + kRequestBudgetUs) {
      t += 1'900'000;
      w.activity(7, t);
      TEST_ASSERT_EQUAL_INT(-1, w.overdue(t));
    }
    TEST_ASSERT_EQUAL_INT(-1, w.overdue(base + kRequestBudgetUs - 1));
    TEST_ASSERT_TRUE(w.over_budget(7, base + kRequestBudgetUs));
    TEST_ASSERT_EQUAL_INT(7, w.overdue(base + kRequestBudgetUs));
    TEST_ASSERT_EQUAL_INT(-1, w.overdue(base + kRequestBudgetUs + 1));
  }
}

void test_over_budget_only_applies_to_the_request_socket() {
  RequestWatch w;
  w.activity(7, 0);
  TEST_ASSERT_TRUE(w.over_budget(7, 6 * kSec));
  TEST_ASSERT_FALSE(w.over_budget(8, 6 * kSec));
  TEST_ASSERT_FALSE(w.over_budget(-1, 6 * kSec));
}

void test_a_finished_request_is_never_cut() {
  RequestWatch w;
  w.activity(7, 0);
  w.activity(7, 2 * kSec);
  w.finished();
  TEST_ASSERT_EQUAL_INT(-1, w.overdue(10 * kSec));
  TEST_ASSERT_FALSE(w.over_budget(7, 10 * kSec));
}

void test_next_request_after_finished_gets_a_fresh_budget() {
  RequestWatch w;
  w.activity(7, 0);
  w.activity(7, 2 * kSec);
  w.finished();
  w.activity(7, 4 * kSec);  // keep-alive: the next request, same socket
  TEST_ASSERT_FALSE(w.over_budget(7, 4 * kSec + kRequestBudgetUs - 1));
  TEST_ASSERT_TRUE(w.over_budget(7, 4 * kSec + kRequestBudgetUs));
}

void test_a_new_socket_starts_a_new_request() {
  RequestWatch w;
  w.activity(7, 0);
  w.activity(9, 4 * kSec);  // httpd moved on: 7 was dropped by httpd itself
  TEST_ASSERT_FALSE(w.over_budget(9, 6 * kSec));
  TEST_ASSERT_EQUAL_INT(-1, w.overdue(6 * kSec));
  w.activity(9, 6 * kSec);
  w.activity(9, 8 * kSec);
  TEST_ASSERT_EQUAL_INT(-1, w.overdue(4 * kSec + kRequestBudgetUs - 1));
  TEST_ASSERT_EQUAL_INT(9, w.overdue(4 * kSec + kRequestBudgetUs));
}

void test_a_stale_record_is_forgotten_not_cut() {
  RequestWatch w;
  w.activity(7, 0);  // the request ended without finished(), e.g. httpd 405
  TEST_ASSERT_EQUAL_INT(-1, w.overdue(kRequestStaleUs + 1));
  TEST_ASSERT_EQUAL_INT(-1, w.overdue(60 * kSec));
  // The same socket speaking again after the gap is a new request.
  w.activity(7, 60 * kSec);
  TEST_ASSERT_FALSE(w.over_budget(7, 60 * kSec + kRequestBudgetUs - 1));
}

void test_a_long_gap_between_operations_restarts_the_budget() {
  RequestWatch w;
  w.activity(7, 0);
  w.activity(7, kRequestStaleUs);      // within the gap: same request
  TEST_ASSERT_TRUE(w.over_budget(7, kRequestBudgetUs));
  w.activity(7, kRequestBudgetUs + kRequestStaleUs + 1);  // gap too long
  TEST_ASSERT_FALSE(w.over_budget(7, kRequestBudgetUs + kRequestStaleUs + 1));
}

void test_an_ota_request_is_exempt_until_it_ends() {
  RequestWatch w;
  w.activity(7, 0);
  w.set_exempt(true);
  for (uint64_t t = 2 * kSec; t < 120 * kSec; t += 2 * kSec) {
    w.activity(7, t);
    TEST_ASSERT_FALSE(w.over_budget(7, t));
    TEST_ASSERT_EQUAL_INT(-1, w.overdue(t));
  }
  w.finished();
  w.activity(7, 130 * kSec);  // the exemption does not leak to the next one
  TEST_ASSERT_TRUE(w.over_budget(7, 130 * kSec + kRequestBudgetUs));
}

// httpd serves one request at a time. A client that drips a header byte
// every 1.9 s never trips the 2 s receive timeout; the watch cuts it at 5 s
// and a second client, served afterwards, is not affected.
void test_header_drip_is_cut_and_the_next_client_is_served() {
  for (uint64_t base : kOffsets) {
    RequestWatch w;
    uint64_t t = base;
    int cut_fd = -1;
    for (int byte = 0; byte < 10 && cut_fd < 0; ++byte) {
      w.activity(11, t);  // the recv hook before each read
      if (w.over_budget(11, t)) break;
      t += 1'900'000;
      cut_fd = w.overdue(t);
    }
    TEST_ASSERT_EQUAL_INT(11, cut_fd);
    TEST_ASSERT_TRUE(elapsed_us(t, base) < kRequestBudgetUs + 2 * kSec);
    w.finished();
    w.activity(12, t + 10);
    TEST_ASSERT_FALSE(w.over_budget(12, t + 10));
    TEST_ASSERT_EQUAL_INT(-1, w.overdue(t + 10));
  }
}

// httpd closes the cut socket before any handler ran (so finished() never
// comes) and hands the same number to the next client. Retries must not
// keep the spent budget alive.
void test_a_reused_socket_number_gets_a_fresh_budget() {
  for (uint64_t base : kOffsets) {
    RequestWatch w;
    w.activity(11, base);
    w.activity(11, base + 1'900'000);
    w.activity(11, base + 3'800'000);  // a drip: never idle for 3 s
    TEST_ASSERT_EQUAL_INT(11, w.overdue(base + kRequestBudgetUs));
    uint64_t t = base + kRequestBudgetUs + 100;
    for (int retry = 0; retry < 20; ++retry) {
      w.opened(11);  // every retry is a new connection on the same number
      w.activity(11, t);
      TEST_ASSERT_FALSE(w.over_budget(11, t));
      TEST_ASSERT_EQUAL_INT(-1, w.overdue(t));
      t += 500'000;  // faster than kRequestStaleUs
    }
    // The last client is still held to the normal budget.
    TEST_ASSERT_TRUE(w.over_budget(11, t - 500'000 + kRequestBudgetUs));
  }
}

void test_opening_another_socket_leaves_the_running_request_alone() {
  RequestWatch w;
  w.activity(7, 0);
  w.activity(7, 1'900'000);
  w.activity(7, 3'800'000);
  w.opened(9);
  TEST_ASSERT_TRUE(w.over_budget(7, kRequestBudgetUs));
  TEST_ASSERT_EQUAL_INT(7, w.overdue(kRequestBudgetUs));
}

// A rejected upload is answered at once, but httpd then reads the declared
// body away before it closes. That drain gets a short budget, even though
// finished() ran and the drain's own reads look like a new request.
void test_the_unread_body_after_a_final_reply_is_cut_quickly() {
  for (uint64_t base : kOffsets) {
    RequestWatch w;
    w.activity(5, base);
    w.closing(5, base + 10);
    w.finished();
    uint64_t t = base + 10;
    while (t < base + 10 + kCloseDrainUs - 1) {
      w.activity(5, t);
      TEST_ASSERT_FALSE(w.over_budget(5, t));
      t += 50'000;
    }
    TEST_ASSERT_FALSE(w.over_budget(5, base + 10 + kCloseDrainUs - 1));
    TEST_ASSERT_TRUE(w.over_budget(5, base + 10 + kCloseDrainUs));
    w.activity(5, base + 10 + kCloseDrainUs + 1);  // still the same drain
    TEST_ASSERT_TRUE(w.over_budget(5, base + 10 + kCloseDrainUs + 1));
    TEST_ASSERT_FALSE(w.over_budget(6, base + 10 + kCloseDrainUs + 1));
  }
}

void test_the_drain_limit_also_holds_for_an_exempt_upload() {
  RequestWatch w;
  w.activity(5, 0);
  w.set_exempt(true);
  w.closing(5, 2 * kSec);
  TEST_ASSERT_FALSE(w.over_budget(5, 2 * kSec + kCloseDrainUs - 1));
  TEST_ASSERT_TRUE(w.over_budget(5, 2 * kSec + kCloseDrainUs));
}

void test_a_new_session_on_the_closing_socket_number_starts_clean() {
  RequestWatch w;
  w.activity(5, 0);
  w.closing(5, 0);
  TEST_ASSERT_TRUE(w.over_budget(5, kCloseDrainUs));
  w.opened(5);
  w.activity(5, kCloseDrainUs + 1000);
  TEST_ASSERT_FALSE(w.over_budget(5, kCloseDrainUs + 1000));
  TEST_ASSERT_FALSE(w.over_budget(5, kCloseDrainUs + 1000 + kCloseDrainUs));
}

// A reader that never drains a 100 KB asset: 1 KB per write, the hook asks
// before each one, and the reply stops at the budget.
void test_slow_reader_stops_the_asset_reply_at_the_budget() {
  RequestWatch w;
  uint64_t t = 0;
  w.activity(5, t);
  size_t sent = 0, left = 100'000;
  bool refused = false;
  while (left > 0) {
    w.activity(5, t);
    if (w.over_budget(5, t)) {
      refused = true;
      break;
    }
    const size_t n = send_slice(left);
    sent += n;
    left -= n;
    t += 900'000;  // every write took 0.9 s: the reader drains slowly
  }
  TEST_ASSERT_TRUE(refused);
  TEST_ASSERT_EQUAL_UINT32(6 * 1024, sent);  // writes at 0..4.5 s, cut at 5.4 s
}

}  // namespace

void run_guard_tests() {
  RUN_TEST(test_constants_are_the_documented_budgets);
  RUN_TEST(test_send_slice_boundaries);
  RUN_TEST(test_deadline_reports_what_is_left);
  RUN_TEST(test_receive_wait_stays_inside_the_deadline);
  RUN_TEST(test_a_public_body_is_given_up_after_one_second);
  RUN_TEST(test_deadline_expires_exactly_at_the_budget);
  RUN_TEST(test_deadline_ignores_a_clock_that_steps_back);
  RUN_TEST(test_body_drip_hits_the_total_deadline);
  RUN_TEST(test_rate_guard_accepts_a_steady_upload);
  RUN_TEST(test_rate_guard_cuts_a_byte_drip_after_one_window);
  RUN_TEST(test_rate_guard_cuts_a_stall_that_follows_a_fast_start);
  RUN_TEST(test_rate_guard_window_minimum_boundary);
  RUN_TEST(test_rate_guard_bytes_do_not_carry_over_between_windows);
  RUN_TEST(test_a_request_over_budget_is_reported_once);
  RUN_TEST(test_over_budget_only_applies_to_the_request_socket);
  RUN_TEST(test_a_finished_request_is_never_cut);
  RUN_TEST(test_next_request_after_finished_gets_a_fresh_budget);
  RUN_TEST(test_a_new_socket_starts_a_new_request);
  RUN_TEST(test_a_stale_record_is_forgotten_not_cut);
  RUN_TEST(test_a_long_gap_between_operations_restarts_the_budget);
  RUN_TEST(test_an_ota_request_is_exempt_until_it_ends);
  RUN_TEST(test_header_drip_is_cut_and_the_next_client_is_served);
  RUN_TEST(test_a_reused_socket_number_gets_a_fresh_budget);
  RUN_TEST(test_opening_another_socket_leaves_the_running_request_alone);
  RUN_TEST(test_the_unread_body_after_a_final_reply_is_cut_quickly);
  RUN_TEST(test_the_drain_limit_also_holds_for_an_exempt_upload);
  RUN_TEST(test_a_new_session_on_the_closing_socket_number_starts_clean);
  RUN_TEST(test_slow_reader_stops_the_asset_reply_at_the_budget);
}
