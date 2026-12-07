#include <unity.h>

#include <cstdint>
#include <initializer_list>

#include "e4m/ports.hpp"
#include "e4m/system/reboot.hpp"
#include "e4m/types.hpp"
#include "fake_clock.hpp"
#include "system_fake_ports.hpp"

using e4m::RebootReason;
using e4m::fakes::FakeClock;
using e4m::fakes::SystemFakePorts;
using e4m::system::RebootCoordinator;
using e4m::system::SysAction;
using Call = SystemFakePorts::Call;

namespace {

constexpr uint64_t kMs = 1000;
constexpr uint64_t kSec = 1'000'000;

#define ASSERT_ACTION(expected, actual) \
  TEST_ASSERT_EQUAL_INT(int(expected), int(actual))

void test_idle_does_nothing() {
  RebootCoordinator c;
  TEST_ASSERT_FALSE(c.pending());
  TEST_ASSERT_FALSE(c.due_us().has_value());
  for (uint64_t t : {uint64_t(0), kSec, UINT64_MAX}) {
    ASSERT_ACTION(SysAction::None, c.tick(t));
  }
}

struct TimingCase {
  const char* name;
  uint64_t request_at;
  uint64_t delay;  // passed to request_reboot
  uint64_t due;    // expected deadline
};

void test_reboot_deadline_table() {
  const TimingCase cases[] = {
      {"default delay", 1 * kSec, 500 * kMs, 1 * kSec + 500 * kMs},
      {"delay 0 is raised", 1 * kSec, 0, 1 * kSec + 500 * kMs},
      {"delay 1 us is raised", 0, 1, 500 * kMs},
      {"delay 499.999 ms is raised", 0, 499'999, 500 * kMs},
      {"delay 500 ms", 0, 500 * kMs, 500 * kMs},
      {"delay 500.001 ms", 0, 500'001, 500'001},
      {"OTA delay 1 s", 2 * kSec, 1 * kSec, 3 * kSec},
      {"saturates, no wrap", UINT64_MAX - 10, kSec, UINT64_MAX},
      {"huge delay saturates", kSec, UINT64_MAX, UINT64_MAX},
      {"past 2^32 ms", 4294967296ull * kMs, 500 * kMs,
       4294967296ull * kMs + 500 * kMs},
  };
  for (const TimingCase& c : cases) {
    RebootCoordinator rc;
    rc.request_reboot(RebootReason::User, c.request_at, c.delay);
    TEST_ASSERT_TRUE_MESSAGE(rc.pending(), c.name);
    TEST_ASSERT_TRUE_MESSAGE(rc.due_us().has_value(), c.name);
    TEST_ASSERT_EQUAL_UINT64_MESSAGE(c.due, *rc.due_us(), c.name);
    // Never earlier than the deadline, always at the deadline.
    if (c.due > 0) {
      ASSERT_ACTION(SysAction::None, rc.tick(c.due - 1));
    }
    ASSERT_ACTION(SysAction::DoReboot, rc.tick(c.due));
  }
}

void test_request_never_acts_synchronously() {
  SystemFakePorts ports;
  RebootCoordinator c;
  c.request_reboot(RebootReason::User, 0);
  c.request_factory_reset(0);
  TEST_ASSERT_TRUE(ports.log.empty());
  TEST_ASSERT_FALSE(c.dispatch(0, ports, ports));
  TEST_ASSERT_FALSE(c.dispatch(500 * kMs - 1, ports, ports));
  TEST_ASSERT_TRUE(ports.log.empty());
  TEST_ASSERT_TRUE(c.dispatch(500 * kMs, ports, ports));
  TEST_ASSERT_FALSE(ports.log.empty());
}

void test_reboot_fires_once_then_goes_quiet() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::Config, 0);
  ASSERT_ACTION(SysAction::DoReboot, c.tick(500 * kMs));
  TEST_ASSERT_FALSE(c.pending());
  TEST_ASSERT_FALSE(c.due_us().has_value());
  for (uint64_t t : {500 * kMs, kSec, 10 * kSec}) {
    ASSERT_ACTION(SysAction::None, c.tick(t));
  }
  // Late requests after the reboot was issued are ignored.
  c.request_reboot(RebootReason::User, 20 * kSec);
  c.request_factory_reset(20 * kSec);
  TEST_ASSERT_FALSE(c.pending());
  ASSERT_ACTION(SysAction::None, c.tick(100 * kSec));
}

void test_tick_before_the_request_time_is_harmless() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::User, 10 * kSec);
  ASSERT_ACTION(SysAction::None, c.tick(0));
  ASSERT_ACTION(SysAction::None, c.tick(10 * kSec));
  ASSERT_ACTION(SysAction::DoReboot, c.tick(10 * kSec + 500 * kMs));
}

void test_late_tick_still_fires() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::User, 0);
  ASSERT_ACTION(SysAction::DoReboot, c.tick(1000 * kSec));
}

// ---- coalescing ------------------------------------------------------

void test_duplicate_reboots_keep_the_first_deadline_and_reason() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::Config, 1 * kSec);
  c.request_reboot(RebootReason::Mqtt, 1 * kSec + 200 * kMs);
  c.request_reboot(RebootReason::User, 1 * kSec + 400 * kMs);
  TEST_ASSERT_EQUAL_UINT64(1 * kSec + 500 * kMs, *c.due_us());
  TEST_ASSERT_EQUAL_INT(int(RebootReason::Config), int(c.reason()));
  ASSERT_ACTION(SysAction::DoReboot, c.tick(1 * kSec + 500 * kMs));
  ASSERT_ACTION(SysAction::None, c.tick(1 * kSec + 900 * kMs));
}

void test_same_deadline_keeps_the_first_reason() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::Config, kSec);
  c.request_reboot(RebootReason::Mqtt, kSec);
  TEST_ASSERT_EQUAL_INT(int(RebootReason::Config), int(c.reason()));
}

void test_a_request_with_an_earlier_deadline_wins() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::Ota, 0, 1 * kSec);  // due 1 s
  c.request_reboot(RebootReason::User, 200 * kMs);   // due 0.7 s
  TEST_ASSERT_EQUAL_UINT64(700 * kMs, *c.due_us());
  TEST_ASSERT_EQUAL_INT(int(RebootReason::User), int(c.reason()));
  ASSERT_ACTION(SysAction::None, c.tick(699'999));
  ASSERT_ACTION(SysAction::DoReboot, c.tick(700 * kMs));
  ASSERT_ACTION(SysAction::None, c.tick(1 * kSec));
}

void test_a_later_deadline_does_not_postpone() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::User, 0);
  c.request_reboot(RebootReason::Ota, 400 * kMs, 5 * kSec);
  TEST_ASSERT_EQUAL_UINT64(500 * kMs, *c.due_us());
  TEST_ASSERT_EQUAL_INT(int(RebootReason::User), int(c.reason()));
}

void test_burst_of_requests_yields_exactly_one_reboot() {
  SystemFakePorts ports;
  RebootCoordinator c;
  for (uint64_t t = 0; t < 400 * kMs; t += 10 * kMs) {
    c.request_reboot(RebootReason::Mqtt, t);
  }
  for (uint64_t t = 0; t < 3 * kSec; t += 5 * kMs) c.dispatch(t, ports, ports);
  TEST_ASSERT_EQUAL_UINT(1, ports.log.size());
  TEST_ASSERT_EQUAL_UINT(1, ports.count(Call::Restart));
  TEST_ASSERT_EQUAL_UINT(0, ports.count(Call::Erase));
}

// ---- factory reset ---------------------------------------------------

void test_factory_reset_erases_then_reboots() {
  RebootCoordinator c;
  c.request_factory_reset(1 * kSec);
  TEST_ASSERT_TRUE(c.pending());
  TEST_ASSERT_EQUAL_UINT64(1 * kSec + 500 * kMs, *c.due_us());
  ASSERT_ACTION(SysAction::None, c.tick(1 * kSec + 500 * kMs - 1));
  ASSERT_ACTION(SysAction::DoErase, c.tick(1 * kSec + 500 * kMs));
  TEST_ASSERT_TRUE(c.pending());
  // The reboot waits for the erase result.
  ASSERT_ACTION(SysAction::None, c.tick(1 * kSec + 600 * kMs));
  c.erase_done(true, 1 * kSec + 700 * kMs);
  ASSERT_ACTION(SysAction::DoReboot, c.tick(1 * kSec + 700 * kMs));
  TEST_ASSERT_FALSE(c.pending());
  ASSERT_ACTION(SysAction::None, c.tick(60 * kSec));
}

void test_dispatch_runs_erase_before_reboot() {
  SystemFakePorts ports;
  RebootCoordinator c;
  c.request_factory_reset(0);
  TEST_ASSERT_FALSE(c.dispatch(499'999, ports, ports));
  TEST_ASSERT_TRUE(ports.log.empty());

  TEST_ASSERT_TRUE(c.dispatch(500 * kMs, ports, ports));
  TEST_ASSERT_EQUAL_UINT(2, ports.log.size());
  TEST_ASSERT_EQUAL_INT(int(Call::Erase), int(ports.log[0].call));
  TEST_ASSERT_EQUAL_INT(int(Call::Restart), int(ports.log[1].call));
  TEST_ASSERT_EQUAL_INT(int(RebootReason::FactoryReset),
                        int(ports.log[1].reason));

  TEST_ASSERT_FALSE(c.dispatch(10 * kSec, ports, ports));
  TEST_ASSERT_EQUAL_UINT(2, ports.log.size());
}

void test_dispatch_of_a_plain_reboot_carries_the_reason() {
  for (RebootReason r : {RebootReason::User, RebootReason::Config,
                         RebootReason::Ota, RebootReason::Watchdog,
                         RebootReason::Mqtt}) {
    SystemFakePorts ports;
    RebootCoordinator c;
    c.request_reboot(r, 0);
    c.dispatch(kSec, ports, ports);
    TEST_ASSERT_EQUAL_UINT(1, ports.log.size());
    TEST_ASSERT_EQUAL_INT(int(Call::Restart), int(ports.log[0].call));
    TEST_ASSERT_EQUAL_INT(int(r), int(ports.log[0].reason));
  }
}

void test_factory_reset_replaces_a_pending_reboot() {
  SystemFakePorts ports;
  RebootCoordinator c;
  c.request_reboot(RebootReason::Config, 1 * kSec);  // due 1.5 s
  c.request_factory_reset(1 * kSec + 200 * kMs);     // due 1.7 s
  TEST_ASSERT_EQUAL_UINT64(1 * kSec + 700 * kMs, *c.due_us());
  // Nothing at the old deadline: the reset response must flush first.
  TEST_ASSERT_FALSE(c.dispatch(1 * kSec + 500 * kMs, ports, ports));
  TEST_ASSERT_TRUE(ports.log.empty());
  TEST_ASSERT_TRUE(c.dispatch(1 * kSec + 700 * kMs, ports, ports));
  TEST_ASSERT_EQUAL_UINT(2, ports.log.size());
  TEST_ASSERT_EQUAL_INT(int(Call::Erase), int(ports.log[0].call));
  TEST_ASSERT_EQUAL_INT(int(Call::Restart), int(ports.log[1].call));
}

void test_a_reboot_never_downgrades_a_factory_reset() {
  SystemFakePorts ports;
  RebootCoordinator c;
  c.request_factory_reset(0);
  c.request_reboot(RebootReason::Ota, 100 * kMs);
  c.request_reboot(RebootReason::User, 0, 0);
  TEST_ASSERT_EQUAL_UINT64(500 * kMs, *c.due_us());
  c.dispatch(500 * kMs, ports, ports);
  TEST_ASSERT_EQUAL_UINT(2, ports.log.size());
  TEST_ASSERT_EQUAL_INT(int(Call::Erase), int(ports.log[0].call));
  TEST_ASSERT_EQUAL_INT(int(Call::Restart), int(ports.log[1].call));
}

void test_duplicate_factory_resets_coalesce_to_the_earliest() {
  SystemFakePorts ports;
  RebootCoordinator c;
  c.request_factory_reset(0);
  c.request_factory_reset(300 * kMs);
  c.request_factory_reset(450 * kMs);
  TEST_ASSERT_EQUAL_UINT64(500 * kMs, *c.due_us());
  for (uint64_t t = 0; t < 5 * kSec; t += 50 * kMs) c.dispatch(t, ports, ports);
  TEST_ASSERT_EQUAL_UINT(1, ports.count(Call::Erase));
  TEST_ASSERT_EQUAL_UINT(1, ports.count(Call::Restart));
}

void test_requests_after_the_erase_started_are_ignored() {
  RebootCoordinator c;
  c.request_factory_reset(0);
  ASSERT_ACTION(SysAction::DoErase, c.tick(500 * kMs));
  TEST_ASSERT_FALSE(c.request_reboot(RebootReason::User, 600 * kMs));
  TEST_ASSERT_FALSE(c.request_factory_reset(600 * kMs));
  c.erase_done(true, 600 * kMs);
  ASSERT_ACTION(SysAction::DoReboot, c.tick(600 * kMs));
  ASSERT_ACTION(SysAction::None, c.tick(10 * kSec));
}

void test_fake_clock_driven_timeline() {
  FakeClock clk;
  SystemFakePorts ports;
  RebootCoordinator c;
  clk.advance_us(5 * kSec);
  c.request_reboot(RebootReason::Ota, clk.now_us(), 1 * kSec);
  for (int i = 0; i < 9; ++i) {
    clk.advance_us(100 * kMs);
    TEST_ASSERT_FALSE(c.dispatch(clk.now_us(), ports, ports));  // up to 5.9 s
  }
  clk.advance_us(100 * kMs);  // 6.0 s
  TEST_ASSERT_TRUE(c.dispatch(clk.now_us(), ports, ports));
  TEST_ASSERT_EQUAL_UINT(1, ports.log.size());
  TEST_ASSERT_EQUAL_INT(int(RebootReason::Ota), int(ports.log[0].reason));
}

}  // namespace

void run_reboot_tests() {
  RUN_TEST(test_idle_does_nothing);
  RUN_TEST(test_reboot_deadline_table);
  RUN_TEST(test_request_never_acts_synchronously);
  RUN_TEST(test_reboot_fires_once_then_goes_quiet);
  RUN_TEST(test_tick_before_the_request_time_is_harmless);
  RUN_TEST(test_late_tick_still_fires);
  RUN_TEST(test_duplicate_reboots_keep_the_first_deadline_and_reason);
  RUN_TEST(test_same_deadline_keeps_the_first_reason);
  RUN_TEST(test_a_request_with_an_earlier_deadline_wins);
  RUN_TEST(test_a_later_deadline_does_not_postpone);
  RUN_TEST(test_burst_of_requests_yields_exactly_one_reboot);
  RUN_TEST(test_factory_reset_erases_then_reboots);
  RUN_TEST(test_dispatch_runs_erase_before_reboot);
  RUN_TEST(test_dispatch_of_a_plain_reboot_carries_the_reason);
  RUN_TEST(test_factory_reset_replaces_a_pending_reboot);
  RUN_TEST(test_a_reboot_never_downgrades_a_factory_reset);
  RUN_TEST(test_duplicate_factory_resets_coalesce_to_the_earliest);
  RUN_TEST(test_requests_after_the_erase_started_are_ignored);
  RUN_TEST(test_fake_clock_driven_timeline);
}
