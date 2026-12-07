#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <unity.h>

#include "e4m/cn105/frame.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/ports.hpp"
#include "e4m/units/convert.hpp"
#include "fake_clock.hpp"
#include "hvac_fake_sink.hpp"
#include "hvac_fake_unit.hpp"

namespace hvactest {

using namespace e4m;
using e4m::fakes::HvacFakeSink;
using e4m::fakes::HvacFakeUart;
using e4m::fakes::HvacFakeUnit;
using e4m::hvac::Hvac;
using e4m::hvac::kNever;

constexpr uint64_t kMs = 1000;
constexpr uint64_t kSec = 1000000;

// Wires the machine to the fake unit and emulates the glue: the machine is
// woken at every next_due_us() and whenever bytes reach the host. Every
// write is checked against the one-in-flight and gap rules.
struct Rig {
  e4m::fakes::FakeClock clock;
  HvacFakeUnit unit;
  HvacFakeUart uart{unit, clock};
  HvacFakeSink sink;
  Hvac hvac{uart, sink};
  std::vector<std::string> violations;

  Rig() {
    sink.clock = &clock;
    uart.on_write = [this](uint64_t t, const uint8_t* d, size_t n) {
      check_write(t, d, n);
    };
  }

  uint64_t now() const { return clock.now_us(); }

  void check_write(uint64_t t, const uint8_t* d, size_t n) {
    if (n < 6) {
      violations.push_back("short packet");
      return;
    }
    if (hvac.request_in_flight()) {
      violations.push_back("write while a request is in flight");
    }
    const uint64_t gap = (d[1] == 0x42 ? 2000 : 1000) * kMs;
    if (have_last_ && t - last_write_ < gap) {
      violations.push_back("send gap violated at t=" + std::to_string(t));
    }
    have_last_ = true;
    last_write_ = t;
  }

  void check_timers() {
    const auto s = hvac.state();
    const uint64_t due = hvac.next_due_us();
    if (s == hvac::State::Connecting || s == hvac::State::Connected) {
      if (due == kNever) violations.push_back("no timer due while active");
    }
  }

  void tick() {
    hvac.tick(now());
    check_timers();
  }

  void run_to(uint64_t target) {
    uint64_t stuck_at = UINT64_MAX;
    int stuck = 0;
    for (;;) {
      tick();
      const uint64_t due = std::min(hvac.next_due_us(), uart.next_event_us());
      if (due > target) break;
      if (due > now()) clock.advance_us(due - now());
      if (now() == stuck_at) {
        TEST_ASSERT_TRUE_MESSAGE(++stuck < 200, "no progress at one instant");
      } else {
        stuck_at = now();
        stuck = 0;
      }
    }
    if (target > now()) clock.advance_us(target - now());
    tick();
  }

  void run_for(uint64_t us) { run_to(now() + us); }

  // Runs until pred() holds; false when `limit_us` passed first.
  bool run_until(const std::function<bool()>& pred, uint64_t limit_us) {
    const uint64_t end = now() + limit_us;
    uint64_t stuck_at = UINT64_MAX;
    int stuck = 0;
    for (;;) {
      tick();
      if (pred()) return true;
      const uint64_t due = std::min(hvac.next_due_us(), uart.next_event_us());
      if (due > end) {
        if (end > now()) clock.advance_us(end - now());
        tick();
        return pred();
      }
      if (due > now()) clock.advance_us(due - now());
      if (now() == stuck_at) {
        TEST_ASSERT_TRUE_MESSAGE(++stuck < 200, "no progress at one instant");
      } else {
        stuck_at = now();
        stuck = 0;
      }
    }
  }

  // Starts the machine and runs until the first settings were published.
  void connect() {
    hvac.start(now());
    const bool ok =
        run_until([this] { return !sink.settings_log.empty(); }, 20 * kSec);
    TEST_ASSERT_TRUE_MESSAGE(ok, "never connected");
  }

  void submit(uint32_t id, const SettingsPatch& p) {
    hvac.submit(HvacSetCmd{id, CmdOrigin::Rest, p});
    tick();
  }

  void remote(float c) {
    hvac.submit(RemoteTempCmd{CmdOrigin::Mqtt, false, c});
    tick();
  }
  void remote_clear() {
    hvac.submit(RemoteTempCmd{CmdOrigin::Mqtt, true, 0.0f});
    tick();
  }

  // Set packets (type 41, command 01) as the host wrote them.
  std::vector<HvacFakeUart::Tx> set_packets() const {
    std::vector<HvacFakeUart::Tx> v;
    for (const auto& t : uart.tx_log) {
      if (t.bytes.size() >= 6 && t.bytes[1] == 0x41 && t.bytes[5] == 0x01) {
        v.push_back(t);
      }
    }
    return v;
  }
  std::vector<HvacFakeUart::Tx> remote_packets() const {
    std::vector<HvacFakeUart::Tx> v;
    for (const auto& t : uart.tx_log) {
      if (t.bytes.size() >= 6 && t.bytes[1] == 0x41 && t.bytes[5] == 0x07) {
        v.push_back(t);
      }
    }
    return v;
  }
  std::vector<HvacFakeUart::Tx> connects() const {
    std::vector<HvacFakeUart::Tx> v;
    for (const auto& t : uart.tx_log) {
      if (t.bytes.size() >= 2 && t.bytes[1] == 0x5A) v.push_back(t);
    }
    return v;
  }

  void expect_clean() {
    for (const auto& v : violations) TEST_MESSAGE(v.c_str());
    TEST_ASSERT_EQUAL_UINT32(0, static_cast<uint32_t>(violations.size()));
    const auto& dc = unit.decoder().counters();
    TEST_ASSERT_EQUAL_UINT32(0, dc.bad_checksum);
    TEST_ASSERT_EQUAL_UINT32(0, dc.bad_header);
    TEST_ASSERT_EQUAL_UINT32(0, unit.bad_remote);
  }

 private:
  bool have_last_ = false;
  uint64_t last_write_ = 0;
};

inline SettingsPatch patch_power(Power p) {
  SettingsPatch s;
  s.power = p;
  return s;
}
inline SettingsPatch patch_temp(float c) {
  SettingsPatch s;
  s.setpoint_c = c;
  return s;
}
inline SettingsPatch patch_mode(Mode m) {
  SettingsPatch s;
  s.mode = m;
  return s;
}
inline SettingsPatch patch_fan(Fan f) {
  SettingsPatch s;
  s.fan = f;
  return s;
}

}  // namespace hvactest
