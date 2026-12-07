#include <unity.h>

#include <cmath>
#include <string>
#include <vector>

#include "e4m/cn105/frame.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/ports.hpp"
#include "e4m/units/convert.hpp"
#include "hvac_rig.hpp"
#include "suites.hpp"

using namespace hvactest;

namespace {

// 2^32 ms and 2^63 us: where 32-bit millisecond and signed 64-bit
// microsecond code breaks. Each scenario below crosses the limit.
constexpr uint64_t kWrapMs32 = 4294967296000ull;  // 2^32 ms in us
constexpr uint64_t kWrapUs63 = uint64_t(1) << 63;
constexpr uint64_t kBases[] = {kWrapMs32 - 40 * kSec, kWrapUs63 - 40 * kSec};

// Everything observable from outside, with times relative to the start.
struct Trace {
  std::vector<std::string> lines;

  void add(const char* what, uint64_t t, uint64_t base, unsigned v = 0) {
    lines.push_back(std::string(what) + "@" + std::to_string(t - base) + ":" +
                    std::to_string(v));
  }
};

Trace run_scenario(uint64_t base) {
  Rig r;
  r.clock.advance_us(base);
  r.unit.room_c = 23.0f;
  r.unit.hz = 30;
  r.unit.operating = true;
  r.connect();
  r.run_for(15 * kSec);
  r.submit(1, patch_power(Power::On));
  r.run_until([&] { return r.sink.results_for(1) >= 1; }, 20 * kSec);
  r.remote(21.5f);
  r.run_for(30 * kSec);
  r.unit.online = false;  // link loss and the reconnect backoff
  r.run_for(90 * kSec);
  r.unit.online = true;
  r.run_for(90 * kSec);
  r.expect_clean();

  Trace tr;
  for (const auto& t : r.uart.tx_log) {
    tr.add(("tx" + std::to_string(t.bytes[1]) + "/" +
            std::to_string(t.bytes.size() > 5 ? t.bytes[5] : 0)).c_str(),
           t.t, base);
  }
  for (const auto& l : r.sink.links) tr.add("link", l.t, base, l.up);
  for (const auto& s : r.sink.settings_log) tr.add("settings", s.t, base);
  for (const auto& s : r.sink.status_log) {
    tr.add("status", s.t, base, s.s.compressor_hz);
  }
  for (const auto& x : r.sink.results) {
    tr.add("result", x.t, base, static_cast<unsigned>(x.r.result));
  }
  return tr;
}

}  // namespace

// ---- clock wrap ----------------------------------------------------------

void test_wrap_connect_poll_and_command_match_the_unwrapped_run() {
  const Trace ref = run_scenario(0);
  TEST_ASSERT_TRUE(ref.lines.size() > 50);
  for (uint64_t base : kBases) {
    const Trace got = run_scenario(base);
    TEST_ASSERT_EQUAL_UINT32(ref.lines.size(), got.lines.size());
    for (size_t i = 0; i < ref.lines.size(); ++i) {
      TEST_ASSERT_EQUAL_STRING(ref.lines[i].c_str(), got.lines[i].c_str());
    }
  }
}

void test_wrap_connect_timeline_and_backoff_are_unchanged() {
  for (uint64_t base : kBases) {
    Rig r;
    r.clock.advance_us(base);
    r.unit.online = false;
    r.hvac.start(r.now());
    r.run_to(base + 190 * kSec);
    // Same table as test_connect_failure_backoff_and_baud_fallback.
    const uint64_t want_ms[] = {1000, 5500, 13000, 25500, 58000, 120500,
                                183000};
    const auto c = r.connects();
    TEST_ASSERT_EQUAL_UINT32(7, c.size());
    for (size_t i = 0; i < 7; ++i) {
      TEST_ASSERT_EQUAL_UINT64(base + want_ms[i] * kMs, c[i].t);
    }
    r.expect_clean();
  }
}

void test_wrap_polling_gap_holds_across_the_boundary() {
  for (uint64_t base : kBases) {
    Rig r;
    r.clock.advance_us(base);
    r.hvac.start(r.now());
    r.run_to(base + 124 * kSec);
    size_t n = 0;
    for (const auto& t : r.uart.tx_log) {
      if (t.bytes.size() < 6 || t.bytes[1] != 0x42) continue;
      TEST_ASSERT_EQUAL_UINT64(base + (3000 + 2000 * n) * kMs, t.t);
      ++n;
    }
    TEST_ASSERT_EQUAL_UINT32(61, n);
    r.expect_clean();
  }
}

void test_wrap_status_keepalive_stays_at_60_seconds() {
  for (uint64_t base : kBases) {
    Rig r;
    r.clock.advance_us(base);
    r.unit.room_c = 23.0f;
    r.connect();
    r.run_for(10 * kSec);
    const size_t before = r.sink.status_log.size();
    r.run_for(95 * kSec);
    TEST_ASSERT_EQUAL_UINT32(before + 1, r.sink.status_log.size());
    const uint64_t gap =
        r.sink.status_log.back().t - r.sink.status_log[before - 1].t;
    TEST_ASSERT_EQUAL_UINT64(60 * kSec, gap);
  }
}

// ---- republish for late subscribers (SYS_BOOT_DONE) -----------------------

void test_republish_before_start_says_nothing() {
  Rig r;
  r.hvac.republish();
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.links.size());
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.settings_log.size());
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.status_log.size());
}

void test_republish_while_connecting_reports_the_link_down() {
  Rig r;
  r.unit.online = false;
  r.hvac.start(r.now());
  r.run_for(3 * kSec);
  r.hvac.republish();
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  TEST_ASSERT_FALSE(r.sink.links[0].up);
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.settings_log.size());
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.status_log.size());
}

void test_republish_when_connected_repeats_link_settings_and_status() {
  Rig r;
  r.unit.room_c = 23.0f;
  r.unit.hz = 30;
  r.connect();
  r.run_for(10 * kSec);
  const size_t settings = r.sink.settings_log.size();
  const size_t status = r.sink.status_log.size();
  const size_t links = r.sink.links.size();
  const size_t tx = r.uart.tx_log.size();
  const uint64_t due = r.hvac.next_due_us();

  r.hvac.republish();
  TEST_ASSERT_EQUAL_UINT32(links + 1, r.sink.links.size());
  TEST_ASSERT_TRUE(r.sink.links.back().up);
  TEST_ASSERT_EQUAL_UINT32(settings + 1, r.sink.settings_log.size());
  TEST_ASSERT_TRUE(r.sink.settings_log.back().s.power == r.unit.s.power);
  TEST_ASSERT_EQUAL_FLOAT(r.unit.s.setpoint_c,
                          r.sink.settings_log.back().s.setpoint_c);
  TEST_ASSERT_EQUAL_UINT32(status + 1, r.sink.status_log.size());
  TEST_ASSERT_EQUAL_FLOAT(23.0f, r.sink.status_log.back().s.room_temp_c);
  TEST_ASSERT_EQUAL_UINT8(30, r.sink.status_log.back().s.compressor_hz);
  // Pure re-announcement: nothing on the wire, the schedule is unchanged.
  TEST_ASSERT_EQUAL_UINT32(tx, r.uart.tx_log.size());
  TEST_ASSERT_EQUAL_UINT64(due, r.hvac.next_due_us());
}

void test_republish_keeps_the_keepalive_phase() {
  Rig r;
  r.connect();
  r.run_for(10 * kSec);
  const size_t before = r.sink.status_log.size();
  r.run_for(20 * kSec);
  r.hvac.republish();  // must not restart the 60 s status keep-alive
  r.run_for(75 * kSec);
  // The republished copy plus the keep-alives of 95 s (one per 60 s).
  const size_t added = r.sink.status_log.size() - before;
  TEST_ASSERT_TRUE(added >= 2 && added <= 3);
}

void test_republish_after_a_link_loss_keeps_the_last_known_values() {
  Rig r;
  r.connect();
  r.run_for(10 * kSec);
  r.unit.online = false;
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               120 * kSec));
  const size_t settings = r.sink.settings_log.size();
  r.hvac.republish();
  TEST_ASSERT_FALSE(r.sink.links.back().up);
  TEST_ASSERT_EQUAL_UINT32(settings + 1, r.sink.settings_log.size());
  TEST_ASSERT_TRUE(r.hvac.snapshot().stale);
}

void run_wrap_republish_tests() {
  RUN_TEST(test_wrap_connect_poll_and_command_match_the_unwrapped_run);
  RUN_TEST(test_wrap_connect_timeline_and_backoff_are_unchanged);
  RUN_TEST(test_wrap_polling_gap_holds_across_the_boundary);
  RUN_TEST(test_wrap_status_keepalive_stays_at_60_seconds);
  RUN_TEST(test_republish_before_start_says_nothing);
  RUN_TEST(test_republish_while_connecting_reports_the_link_down);
  RUN_TEST(test_republish_when_connected_repeats_link_settings_and_status);
  RUN_TEST(test_republish_keeps_the_keepalive_phase);
  RUN_TEST(test_republish_after_a_link_loss_keeps_the_last_known_values);
}
