#include <unity.h>

#include <cstdint>

#include "e4m/ports.hpp"
#include "e4m/system/reboot.hpp"
#include "e4m/types.hpp"
#include "fake_clock.hpp"
#include "system_fake_locks.hpp"
#include "system_fake_ports.hpp"

using e4m::RebootReason;
using e4m::fakes::FakeClock;
using e4m::fakes::LockGraph;
using e4m::fakes::RankedLock;
using e4m::fakes::SystemFakePorts;
using e4m::system::SysCoordinator;
using Call = SystemFakePorts::Call;

namespace {

constexpr uint64_t kMs = 1000;
constexpr uint64_t kSec = 1'000'000;

// Firmware lock order: api -> settings -> system -> logbus.
constexpr int kApi = 1;
constexpr int kSettings = 2;
constexpr int kSystem = 3;

struct Rig {
  LockGraph graph;
  RankedLock api{graph, kApi, "api"};
  RankedLock settings{graph, kSettings, "settings"};
  RankedLock sys_lock{graph, kSystem, "system"};
  FakeClock clock;
  SystemFakePorts ports;
  SysCoordinator coordinator{sys_lock};
  bool system_held_in_port = false;
  unsigned settings_taken_by_erase = 0;

  Rig() {
    ports.on_call = &Rig::in_port;
    ports.on_call_ctx = this;
  }

  // What a port does on target: erase takes the settings lock.
  static void in_port(void* self) {
    auto* r = static_cast<Rig*>(self);
    if (r->sys_lock.held()) r->system_held_in_port = true;
    r->settings.lock();
    ++r->settings_taken_by_erase;
    r->settings.unlock();
  }

  // A REST handler: api lock -> settings lock -> request.
  void rest_request_reset() {
    api.lock();
    settings.lock();
    coordinator.request_factory_reset(clock.now_us());
    settings.unlock();
    api.unlock();
  }
  void rest_request_reboot(RebootReason r) {
    api.lock();
    settings.lock();
    coordinator.request_reboot(r, clock.now_us(), kSec);
    settings.unlock();
    api.unlock();
  }
};

}  // namespace

void test_the_checker_catches_the_old_inversion() {
  // The pre-fix on_due: system lock held while the erase takes settings.
  LockGraph g;
  RankedLock sys_lock(g, kSystem, "system");
  RankedLock settings(g, kSettings, "settings");
  sys_lock.lock();
  settings.lock();
  settings.unlock();
  sys_lock.unlock();
  TEST_ASSERT_EQUAL_UINT(1, g.violations.size());
}

void test_requests_follow_the_documented_order() {
  Rig r;
  r.rest_request_reset();
  r.rest_request_reboot(RebootReason::User);
  TEST_ASSERT_EQUAL_UINT(0, r.graph.violations.size());
}

void test_ports_run_without_the_system_lock() {
  Rig r;
  r.rest_request_reset();
  r.clock.advance_us(600 * kMs);
  const auto res = r.coordinator.run_due(r.clock, r.ports, r.ports);
  TEST_ASSERT_TRUE(res.ran);
  TEST_ASSERT_EQUAL_UINT(1, r.ports.count(Call::Erase));
  TEST_ASSERT_EQUAL_UINT(1, r.ports.count(Call::Restart));
  TEST_ASSERT_FALSE(r.system_held_in_port);
  TEST_ASSERT_EQUAL_UINT(2, r.settings_taken_by_erase);  // erase + restart
  TEST_ASSERT_EQUAL_UINT(0, r.graph.violations.size());
}

void test_a_failing_erase_retry_path_keeps_the_order() {
  Rig r;
  r.ports.erase_ok = false;
  r.rest_request_reset();
  for (int i = 0; i < 100; ++i) {
    r.clock.advance_us(100 * kMs);
    r.coordinator.run_due(r.clock, r.ports, r.ports);
  }
  TEST_ASSERT_EQUAL_UINT(0, r.ports.count(Call::Restart));
  TEST_ASSERT_EQUAL_UINT(4, r.ports.log.size());
  TEST_ASSERT_FALSE(r.system_held_in_port);
  TEST_ASSERT_EQUAL_UINT(0, r.graph.violations.size());
}

void test_requests_interleaved_with_the_timer_stay_ordered() {
  Rig r;
  for (int i = 0; i < 20; ++i) {
    r.rest_request_reboot(RebootReason::Config);
    r.clock.advance_us(100 * kMs);
    r.coordinator.run_due(r.clock, r.ports, r.ports);
    r.rest_request_reset();
    r.coordinator.run_due(r.clock, r.ports, r.ports);
  }
  TEST_ASSERT_FALSE(r.system_held_in_port);
  TEST_ASSERT_EQUAL_UINT(0, r.graph.violations.size());
}

void test_due_us_reflects_the_schedule_through_the_wrapper() {
  Rig r;
  TEST_ASSERT_FALSE(r.coordinator.due_us().has_value());
  r.rest_request_reboot(RebootReason::Ota);
  TEST_ASSERT_TRUE(r.coordinator.due_us().has_value());
  TEST_ASSERT_EQUAL_UINT64(1 * kSec, *r.coordinator.due_us());
  TEST_ASSERT_EQUAL_UINT(0, r.graph.violations.size());
}

void run_lock_order_tests() {
  RUN_TEST(test_the_checker_catches_the_old_inversion);
  RUN_TEST(test_requests_follow_the_documented_order);
  RUN_TEST(test_ports_run_without_the_system_lock);
  RUN_TEST(test_a_failing_erase_retry_path_keeps_the_order);
  RUN_TEST(test_requests_interleaved_with_the_timer_stay_ordered);
  RUN_TEST(test_due_us_reflects_the_schedule_through_the_wrapper);
}
