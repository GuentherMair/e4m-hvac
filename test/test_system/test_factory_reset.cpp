#include <unity.h>

#include <cstdint>
#include <vector>

#include "e4m/ports.hpp"
#include "e4m/system/reboot.hpp"
#include "e4m/types.hpp"
#include "fake_clock.hpp"
#include "system_fake_ports.hpp"

using e4m::RebootReason;
using e4m::fakes::FakeClock;
using e4m::fakes::SystemFakePorts;
using e4m::system::DispatchResult;
using e4m::system::RebootCoordinator;
using e4m::system::SysAction;
using Call = SystemFakePorts::Call;

namespace {

constexpr uint64_t kMs = 1000;
constexpr uint64_t kSec = 1'000'000;
constexpr uint64_t kGap = RebootCoordinator::kEraseRetryGapUs;

// Runs the coordinator on a fake clock until nothing is due for a while.
struct Rig {
  FakeClock clock;
  SystemFakePorts ports;
  RebootCoordinator c;
  bool failed_reported = false;

  void run_for(uint64_t span_us, uint64_t step_us = 50 * kMs) {
    for (uint64_t t = 0; t <= span_us; t += step_us) {
      const DispatchResult r = c.dispatch(clock.now_us(), ports, ports);
      failed_reported |= r.reset_failed;
      clock.advance_us(step_us);
    }
  }
};

struct Case {
  const char* name;
  std::vector<bool> script;  // results of the successive erase calls
  size_t erases;             // plain erase calls expected
  size_t deeps;              // deep erase calls expected
  bool reboots;
};

}  // namespace

void test_erase_result_table() {
  const Case cases[] = {
      {"first erase works", {true}, 1, 0, true},
      {"second try works", {false, true}, 2, 0, true},
      {"third try works", {false, false, true}, 3, 0, true},
      {"deep erase rescues", {false, false, false, true}, 3, 1, true},
      {"everything fails", {false, false, false, false}, 3, 1, false},
  };
  for (const Case& k : cases) {
    Rig r;
    r.ports.erase_script = k.script;
    r.ports.erase_ok = false;
    r.c.request_factory_reset(r.clock.now_us());
    r.run_for(10 * kSec);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(k.erases, r.ports.count(Call::Erase),
                                   k.name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(k.deeps, r.ports.count(Call::EraseDeep),
                                   k.name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(k.reboots ? 1 : 0,
                                   r.ports.count(Call::Restart), k.name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(k.reboots ? 0 : 1, r.failed_reported ? 1 : 0,
                                  k.name);
    TEST_ASSERT_FALSE_MESSAGE(r.c.pending(), k.name);
  }
}

void test_a_failed_erase_never_reboots() {
  Rig r;
  r.ports.erase_ok = false;
  r.c.request_factory_reset(0);
  r.run_for(60 * kSec);
  TEST_ASSERT_EQUAL_UINT(0, r.ports.count(Call::Restart));
  TEST_ASSERT_TRUE(r.failed_reported);
  // Order: the three plain attempts, then the deep one, nothing after.
  TEST_ASSERT_EQUAL_UINT(4, r.ports.log.size());
  TEST_ASSERT_EQUAL_INT(int(Call::Erase), int(r.ports.log[0].call));
  TEST_ASSERT_EQUAL_INT(int(Call::Erase), int(r.ports.log[1].call));
  TEST_ASSERT_EQUAL_INT(int(Call::Erase), int(r.ports.log[2].call));
  TEST_ASSERT_EQUAL_INT(int(Call::EraseDeep), int(r.ports.log[3].call));
}

void test_retries_are_spaced_by_the_gap() {
  RebootCoordinator c;
  SystemFakePorts ports;
  ports.erase_ok = false;
  c.request_factory_reset(0);
  TEST_ASSERT_TRUE(c.dispatch(500 * kMs, ports, ports).ran);  // attempt 1
  TEST_ASSERT_EQUAL_UINT(1, ports.log.size());
  TEST_ASSERT_EQUAL_UINT64(500 * kMs + kGap, *c.due_us());
  TEST_ASSERT_FALSE(c.dispatch(500 * kMs + kGap - 1, ports, ports).ran);
  TEST_ASSERT_TRUE(c.dispatch(500 * kMs + kGap, ports, ports).ran);  // 2
  TEST_ASSERT_EQUAL_UINT(2, ports.log.size());
}

void test_the_device_accepts_a_new_reset_after_a_failure() {
  Rig r;
  r.ports.erase_script = {false, false, false, false};  // first reset fails
  r.c.request_factory_reset(r.clock.now_us());
  r.run_for(10 * kSec);
  TEST_ASSERT_TRUE(r.failed_reported);
  TEST_ASSERT_FALSE(r.c.pending());
  TEST_ASSERT_EQUAL_UINT(0, r.ports.count(Call::Restart));

  // The next press works: the script is exhausted, erase_ok is true.
  r.ports.erase_ok = true;
  r.failed_reported = false;
  TEST_ASSERT_TRUE(r.c.request_factory_reset(r.clock.now_us()).has_value());
  r.run_for(5 * kSec);
  TEST_ASSERT_EQUAL_UINT(1, r.ports.count(Call::Restart));
  TEST_ASSERT_FALSE(r.failed_reported);
}

void test_a_plain_reboot_is_not_held_back_by_erase_logic() {
  Rig r;
  r.ports.erase_ok = false;
  r.c.request_reboot(RebootReason::Ota, 0, kSec);
  r.run_for(5 * kSec);
  TEST_ASSERT_EQUAL_UINT(1, r.ports.count(Call::Restart));
  TEST_ASSERT_EQUAL_UINT(0, r.ports.count(Call::Erase));
}

void test_a_reboot_request_during_the_retry_wait_is_ignored() {
  RebootCoordinator c;
  SystemFakePorts ports;
  ports.erase_ok = false;
  c.request_factory_reset(0);
  c.dispatch(500 * kMs, ports, ports);
  TEST_ASSERT_FALSE(c.request_reboot(RebootReason::User, 600 * kMs));
  TEST_ASSERT_FALSE(c.request_factory_reset(600 * kMs));
  TEST_ASSERT_EQUAL_UINT(0, ports.count(Call::Restart));
}

void test_erase_done_outside_an_erase_is_ignored() {
  RebootCoordinator c;
  c.erase_done(true, 0);
  TEST_ASSERT_FALSE(c.pending());
  c.request_reboot(RebootReason::User, 0);
  c.erase_done(false, 0);
  TEST_ASSERT_EQUAL_INT(int(SysAction::DoReboot),
                        int(c.tick(500 * kMs)));
}

// ---- what a request reports for SysEvent::Rebooting ------------------

void test_planned_carries_reason_and_effective_delay() {
  RebootCoordinator c;
  auto p = c.request_reboot(RebootReason::Ota, 10 * kSec, 1 * kSec);
  TEST_ASSERT_TRUE(p.has_value());
  TEST_ASSERT_EQUAL_INT(int(RebootReason::Ota), int(p->reason));
  TEST_ASSERT_EQUAL_UINT32(1000, p->delay_ms);

  RebootCoordinator d;
  p = d.request_reboot(RebootReason::Mqtt, 0, 0);  // raised to the minimum
  TEST_ASSERT_EQUAL_UINT32(500, p->delay_ms);

  RebootCoordinator e;
  p = e.request_reboot(RebootReason::User, 0, 500'001);  // rounds up
  TEST_ASSERT_EQUAL_UINT32(501, p->delay_ms);

  RebootCoordinator f;
  p = f.request_reboot(RebootReason::User, 0, UINT64_MAX);  // saturates
  TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, p->delay_ms);
}

void test_planned_is_reported_only_when_the_schedule_changes() {
  RebootCoordinator c;
  TEST_ASSERT_TRUE(c.request_reboot(RebootReason::Config, 0).has_value());
  // Later or equal deadline: coalesced, nothing new to announce.
  TEST_ASSERT_FALSE(c.request_reboot(RebootReason::Mqtt, 100 * kMs));
  TEST_ASSERT_FALSE(c.request_reboot(RebootReason::Mqtt, 0));
  // An earlier one is announced with its own reason and delay.
  RebootCoordinator d;
  d.request_reboot(RebootReason::Ota, 0, 2 * kSec);
  const auto p = d.request_reboot(RebootReason::User, 1 * kSec);
  TEST_ASSERT_TRUE(p.has_value());
  TEST_ASSERT_EQUAL_INT(int(RebootReason::User), int(p->reason));
  TEST_ASSERT_EQUAL_UINT32(500, p->delay_ms);
}

void test_factory_reset_is_announced_as_such_and_replaces_a_reboot() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::Config, 0);
  auto p = c.request_factory_reset(200 * kMs);
  TEST_ASSERT_TRUE(p.has_value());
  TEST_ASSERT_EQUAL_INT(int(RebootReason::FactoryReset), int(p->reason));
  TEST_ASSERT_EQUAL_UINT32(500, p->delay_ms);
  // A second reset in the same window changes nothing.
  TEST_ASSERT_FALSE(c.request_factory_reset(300 * kMs));
  // A reboot after a reset never downgrades or announces anything.
  TEST_ASSERT_FALSE(c.request_reboot(RebootReason::User, 0));
}

void test_requests_after_the_reboot_was_issued_are_not_announced() {
  RebootCoordinator c;
  c.request_reboot(RebootReason::User, 0);
  c.tick(500 * kMs);
  TEST_ASSERT_FALSE(c.request_reboot(RebootReason::User, 600 * kMs));
  TEST_ASSERT_FALSE(c.request_factory_reset(600 * kMs));
}

void run_factory_reset_tests() {
  RUN_TEST(test_erase_result_table);
  RUN_TEST(test_a_failed_erase_never_reboots);
  RUN_TEST(test_retries_are_spaced_by_the_gap);
  RUN_TEST(test_the_device_accepts_a_new_reset_after_a_failure);
  RUN_TEST(test_a_plain_reboot_is_not_held_back_by_erase_logic);
  RUN_TEST(test_a_reboot_request_during_the_retry_wait_is_ignored);
  RUN_TEST(test_erase_done_outside_an_erase_is_ignored);
  RUN_TEST(test_planned_carries_reason_and_effective_delay);
  RUN_TEST(test_planned_is_reported_only_when_the_schedule_changes);
  RUN_TEST(test_factory_reset_is_announced_as_such_and_replaces_a_reboot);
  RUN_TEST(test_requests_after_the_reboot_was_issued_are_not_announced);
}
