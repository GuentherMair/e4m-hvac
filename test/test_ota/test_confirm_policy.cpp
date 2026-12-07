#include <unity.h>

#include <cstdint>
#include <initializer_list>

#include "e4m/ota/confirm_policy.hpp"
#include "e4m/ports.hpp"
#include "fake_clock.hpp"

using e4m::fakes::FakeClock;
using e4m::ota::ConfirmAction;
using e4m::ota::ConfirmPolicy;

namespace {

constexpr uint64_t kSec = 1'000'000;

#define ASSERT_ACTION(expected, actual) \
  TEST_ASSERT_EQUAL_INT(int(expected), int(actual))

struct Inputs {
  bool net;
  bool ap;
  bool http;
  bool setup;
};

struct Case {
  const char* name;
  Inputs in;
  uint64_t at_us;
  ConfirmAction expect;
};

// Inputs held constant from arm() at t = 0; one tick at `at_us`.
void test_decision_table_at_fixed_inputs() {
  const ConfirmAction kNone = ConfirmAction::None;
  const ConfirmAction kMark = ConfirmAction::MarkValid;
  const Case cases[] = {
      {"all down", {0, 0, 0, 0}, 3600 * kSec, kNone},
      {"net+http at 0", {1, 0, 1, 0}, 0, kNone},
      {"net+http at 59.999999 s", {1, 0, 1, 0}, 60 * kSec - 1, kNone},
      {"net+http at 60 s", {1, 0, 1, 0}, 60 * kSec, kMark},
      {"net+http at 61 s", {1, 0, 1, 0}, 61 * kSec, kMark},
      {"ap+http at 60 s", {0, 1, 1, 0}, 60 * kSec, kMark},
      {"ap+http at 59.999999 s", {0, 1, 1, 0}, 60 * kSec - 1, kNone},
      {"net+ap+http at 60 s", {1, 1, 1, 0}, 60 * kSec, kMark},
      {"http only", {0, 0, 1, 0}, 3600 * kSec, kNone},
      {"net only", {1, 0, 0, 0}, 3600 * kSec, kNone},
      {"ap only", {0, 1, 0, 0}, 3600 * kSec, kNone},
      {"net+ap no http", {1, 1, 0, 0}, 3600 * kSec, kNone},
      {"setup alone at 0", {0, 0, 0, 1}, 0, kMark},
      {"setup alone at 1 s", {0, 0, 0, 1}, 1 * kSec, kMark},
      {"setup + ap, no http", {0, 1, 0, 1}, 5 * kSec, kMark},
      {"setup with everything at 0", {1, 1, 1, 1}, 0, kMark},
  };
  for (const Case& c : cases) {
    ConfirmPolicy p(true);
    p.set_net_up(c.in.net);
    p.set_ap_up(c.in.ap);
    p.set_http_serving(c.in.http);
    p.set_setup_mode(c.in.setup);
    p.arm(0);
    TEST_ASSERT_EQUAL_INT_MESSAGE(int(c.expect), int(p.tick(c.at_us)), c.name);
  }
}

void test_mark_valid_is_returned_once() {
  ConfirmPolicy p(true);
  p.set_net_up(true);
  p.set_http_serving(true);
  p.arm(0);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(60 * kSec));
  TEST_ASSERT_FALSE(p.pending());
  for (uint64_t t = 60 * kSec; t < 300 * kSec; t += 7 * kSec) {
    ASSERT_ACTION(ConfirmAction::None, p.tick(t));
  }
}

void test_nothing_to_confirm_when_not_pending() {
  ConfirmPolicy p(false);
  p.set_net_up(true);
  p.set_ap_up(true);
  p.set_http_serving(true);
  p.set_setup_mode(true);
  p.arm(0);
  TEST_ASSERT_FALSE(p.pending());
  for (uint64_t t : {uint64_t(0), 60 * kSec, 3600 * kSec}) {
    ASSERT_ACTION(ConfirmAction::None, p.tick(t));
  }
}

void test_clean_boot_timeline() {
  FakeClock clk;
  ConfirmPolicy p(true);
  p.arm(clk.now_us());
  ASSERT_ACTION(ConfirmAction::None, p.tick(clk.now_us()));

  clk.advance_us(2 * kSec);
  p.set_ap_up(true);  // setup AP first, then STA
  ASSERT_ACTION(ConfirmAction::None, p.tick(clk.now_us()));
  clk.advance_us(3 * kSec);
  p.set_net_up(true);
  p.set_ap_up(false);
  clk.advance_us(1 * kSec);
  p.set_http_serving(true);  // t = 6 s
  ASSERT_ACTION(ConfirmAction::None, p.tick(clk.now_us()));

  clk.advance_us(53 * kSec + 999'999);  // t = 59.999999 s
  ASSERT_ACTION(ConfirmAction::None, p.tick(clk.now_us()));
  clk.advance_us(1);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(clk.now_us()));
  clk.advance_us(kSec);
  ASSERT_ACTION(ConfirmAction::None, p.tick(clk.now_us()));
}

void test_late_network_delays_confirmation() {
  ConfirmPolicy p(true);
  p.set_http_serving(true);
  p.arm(0);
  ASSERT_ACTION(ConfirmAction::None, p.tick(60 * kSec));
  ASSERT_ACTION(ConfirmAction::None, p.tick(120 * kSec));
  p.set_net_up(true);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(121 * kSec));
}

void test_late_http_delays_confirmation() {
  ConfirmPolicy p(true);
  p.set_net_up(true);
  p.arm(0);
  ASSERT_ACTION(ConfirmAction::None, p.tick(90 * kSec));
  p.set_http_serving(true);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(90 * kSec));
}

// The conditions are judged at the tick, not latched: a link that is down
// at the 60 s mark postpones the decision.
void test_link_flap_around_the_mark() {
  ConfirmPolicy p(true);
  p.set_net_up(true);
  p.set_http_serving(true);
  p.arm(0);
  ASSERT_ACTION(ConfirmAction::None, p.tick(30 * kSec));
  p.set_net_up(false);
  ASSERT_ACTION(ConfirmAction::None, p.tick(60 * kSec));
  ASSERT_ACTION(ConfirmAction::None, p.tick(61 * kSec));
  p.set_net_up(true);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(62 * kSec));
}

void test_a_drop_before_the_mark_is_forgiven_once_back() {
  ConfirmPolicy p(true);
  p.set_net_up(true);
  p.set_http_serving(true);
  p.arm(0);
  p.tick(10 * kSec);
  p.set_net_up(false);
  p.tick(20 * kSec);
  p.set_net_up(true);
  ASSERT_ACTION(ConfirmAction::None, p.tick(59 * kSec));
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(60 * kSec));
}

void test_setup_mode_is_latched() {
  ConfirmPolicy p(true);
  p.arm(0);
  ASSERT_ACTION(ConfirmAction::None, p.tick(10 * kSec));
  p.set_setup_mode(true);
  p.set_setup_mode(false);  // window closed again before the next tick
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(10 * kSec));
}

void test_setup_mode_in_the_first_second_confirms_immediately() {
  ConfirmPolicy p(true);
  p.arm(0);
  p.set_setup_mode(true);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(500'000));
}

void test_inputs_before_arm_count_but_the_clock_starts_at_arm() {
  ConfirmPolicy p(true);
  p.set_net_up(true);
  p.set_http_serving(true);
  ASSERT_ACTION(ConfirmAction::None, p.tick(0));
  ASSERT_ACTION(ConfirmAction::None, p.tick(500 * kSec));  // not armed
  p.arm(1000 * kSec);
  ASSERT_ACTION(ConfirmAction::None, p.tick(1059 * kSec));
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(1060 * kSec));
}

void test_setup_before_arm_confirms_once_armed() {
  ConfirmPolicy p(true);
  p.set_setup_mode(true);
  ASSERT_ACTION(ConfirmAction::None, p.tick(5 * kSec));
  p.arm(6 * kSec);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(6 * kSec));
}

void test_time_going_backwards_never_confirms() {
  ConfirmPolicy p(true);
  p.set_net_up(true);
  p.set_http_serving(true);
  p.arm(100 * kSec);
  ASSERT_ACTION(ConfirmAction::None, p.tick(0));
  ASSERT_ACTION(ConfirmAction::None, p.tick(99 * kSec));
}

void test_late_in_a_long_uptime_uses_64_bit_time() {
  // 2^32 us and 2^32 ms later: no wrap effects.
  for (uint64_t base : {uint64_t(1) << 32, uint64_t(4294967296000ull),
                        UINT64_MAX - 100 * kSec}) {
    ConfirmPolicy p(true);
    p.set_net_up(true);
    p.set_http_serving(true);
    p.arm(base);
    ASSERT_ACTION(ConfirmAction::None, p.tick(base + 60 * kSec - 1));
    ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(base + 60 * kSec));
  }
}

void test_failed_mark_valid_is_offered_again() {
  ConfirmPolicy p(true);
  p.set_net_up(true);
  p.set_http_serving(true);
  p.arm(0);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(60 * kSec));
  p.mark_failed();
  TEST_ASSERT_TRUE(p.pending());
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(61 * kSec));
  ASSERT_ACTION(ConfirmAction::None, p.tick(62 * kSec));
}

// ota::start() arms the window itself: BootDone may never arrive (the event
// is posted once and can be lost), the image must still be confirmed.
void test_armed_at_construction_needs_no_boot_done() {
  const uint64_t starts[] = {0, 3 * kSec, 4294967296000ull * 1000,
                             (uint64_t(1) << 63) - 10 * kSec};
  for (uint64_t t0 : starts) {
    ConfirmPolicy p(true, t0);
    p.set_ap_up(true);
    p.set_http_serving(true);
    ASSERT_ACTION(ConfirmAction::None, p.tick(t0 + 60 * kSec - 1));
    ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(t0 + 60 * kSec));
    ASSERT_ACTION(ConfirmAction::None, p.tick(t0 + 61 * kSec));
  }
}

void test_armed_at_construction_still_waits_for_the_inputs() {
  ConfirmPolicy p(true, 0);
  ASSERT_ACTION(ConfirmAction::None, p.tick(600 * kSec));
  p.set_net_up(true);
  ASSERT_ACTION(ConfirmAction::None, p.tick(600 * kSec));  // no http yet
  p.set_http_serving(true);
  ASSERT_ACTION(ConfirmAction::MarkValid, p.tick(600 * kSec));
}

void test_a_valid_image_armed_at_construction_stays_quiet() {
  ConfirmPolicy p(false, 0);
  p.set_net_up(true);
  p.set_http_serving(true);
  ASSERT_ACTION(ConfirmAction::None, p.tick(3600 * kSec));
}

void test_mark_failed_on_a_valid_image_does_nothing() {
  ConfirmPolicy p(false);
  p.arm(0);
  p.mark_failed();
  ASSERT_ACTION(ConfirmAction::None, p.tick(3600 * kSec));
}

}  // namespace

void run_confirm_policy_tests() {
  RUN_TEST(test_decision_table_at_fixed_inputs);
  RUN_TEST(test_mark_valid_is_returned_once);
  RUN_TEST(test_nothing_to_confirm_when_not_pending);
  RUN_TEST(test_clean_boot_timeline);
  RUN_TEST(test_late_network_delays_confirmation);
  RUN_TEST(test_late_http_delays_confirmation);
  RUN_TEST(test_link_flap_around_the_mark);
  RUN_TEST(test_a_drop_before_the_mark_is_forgiven_once_back);
  RUN_TEST(test_setup_mode_is_latched);
  RUN_TEST(test_setup_mode_in_the_first_second_confirms_immediately);
  RUN_TEST(test_inputs_before_arm_count_but_the_clock_starts_at_arm);
  RUN_TEST(test_setup_before_arm_confirms_once_armed);
  RUN_TEST(test_time_going_backwards_never_confirms);
  RUN_TEST(test_late_in_a_long_uptime_uses_64_bit_time);
  RUN_TEST(test_failed_mark_valid_is_offered_again);
  RUN_TEST(test_armed_at_construction_needs_no_boot_done);
  RUN_TEST(test_armed_at_construction_still_waits_for_the_inputs);
  RUN_TEST(test_a_valid_image_armed_at_construction_stays_quiet);
  RUN_TEST(test_mark_failed_on_a_valid_image_does_nothing);
}
