#include <unity.h>

#include "e4m/cn105/frame.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/ports.hpp"
#include "e4m/units/convert.hpp"
#include "hvac_rig.hpp"
#include "suites.hpp"

using namespace hvactest;

void test_connect_success_timeline() {
  Rig r;
  r.hvac.start(r.now());
  TEST_ASSERT_EQUAL(static_cast<int>(hvac::State::Connecting),
                    static_cast<int>(r.hvac.state()));
  TEST_ASSERT_EQUAL_UINT64(1000 * kMs, r.hvac.next_due_us());
  r.run_until([&] { return r.sink.link_ups() == 1; }, 5 * kSec);

  // 1000 ms settle, then one connect request at 2400 baud.
  TEST_ASSERT_EQUAL_UINT32(1, r.connects().size());
  TEST_ASSERT_EQUAL_UINT64(1000 * kMs, r.connects()[0].t);
  TEST_ASSERT_EQUAL_UINT32(1, r.uart.baud_log.size());
  TEST_ASSERT_EQUAL_UINT32(2400, r.uart.baud_log[0].baud);
  TEST_ASSERT_TRUE(r.sink.links[0].t > 1000 * kMs);
  TEST_ASSERT_TRUE(r.sink.links[0].t < 1500 * kMs);
  TEST_ASSERT_TRUE(r.hvac.connected());

  // The first request after the handshake is the settings one, after the
  // 2000 ms info gap counted from the connect packet.
  r.run_for(3 * kSec);
  const auto& tx = r.uart.tx_log;
  TEST_ASSERT_TRUE(tx.size() >= 2);
  TEST_ASSERT_EQUAL_HEX8(0x42, tx[1].bytes[1]);
  TEST_ASSERT_EQUAL_HEX8(0x02, tx[1].bytes[5]);
  TEST_ASSERT_EQUAL_UINT64(3000 * kMs, tx[1].t);

  TEST_ASSERT_EQUAL_UINT32(1, r.sink.settings_log.size());
  const HvacSettings& s = r.sink.settings_log[0].s;
  TEST_ASSERT_TRUE(s.power == r.unit.s.power);
  TEST_ASSERT_TRUE(s.mode == r.unit.s.mode);
  TEST_ASSERT_EQUAL_FLOAT(r.unit.s.setpoint_c, s.setpoint_c);
  const hvac::Snapshot snap = r.hvac.snapshot();
  TEST_ASSERT_TRUE(snap.link);
  TEST_ASSERT_FALSE(snap.stale);
  TEST_ASSERT_TRUE(snap.settings_valid);
  TEST_ASSERT_EQUAL_UINT32(2400, snap.baud);
  r.expect_clean();
}

void test_connect_failure_backoff_and_baud_fallback() {
  Rig r;
  r.unit.online = false;
  r.hvac.start(r.now());
  r.run_to(190 * kSec);

  // attempt start + 1000 ms settle; failures back off 2, 5, 10, 30, 60, 60 s.
  const uint64_t want_ms[] = {1000, 5500, 13000, 25500, 58000, 120500, 183000};
  const auto c = r.connects();
  TEST_ASSERT_EQUAL_UINT32(7, c.size());
  for (size_t i = 0; i < 7; ++i) {
    TEST_ASSERT_EQUAL_UINT64(want_ms[i] * kMs, c[i].t);
  }
  // Two tries at 2400, then the other rate alternating.
  const uint32_t want_baud[] = {2400, 2400, 9600, 2400, 9600, 2400, 9600};
  TEST_ASSERT_EQUAL_UINT32(7, r.uart.baud_log.size());
  for (size_t i = 0; i < 7; ++i) {
    TEST_ASSERT_EQUAL_UINT32(want_baud[i], r.uart.baud_log[i].baud);
  }
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.links.size());
  TEST_ASSERT_EQUAL(static_cast<int>(hvac::State::Connecting),
                    static_cast<int>(r.hvac.state()));
  r.expect_clean();
}

void test_fallback_unit_at_9600_connects_and_baud_is_remembered() {
  Rig r;
  r.unit.baud = 9600;
  r.hvac.start(r.now());
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 1; },
                               30 * kSec));
  // Third attempt: 2400, 2400, 9600.
  TEST_ASSERT_EQUAL_UINT32(3, r.connects().size());
  TEST_ASSERT_EQUAL_UINT32(9600, r.hvac.snapshot().baud);

  r.run_for(10 * kSec);
  r.unit.power_off();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               30 * kSec));
  const size_t mark = r.uart.baud_log.size();
  r.run_for(20 * kSec);
  r.unit.power_on();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 2; },
                               120 * kSec));
  // The first attempt after the loss already uses the remembered rate.
  TEST_ASSERT_TRUE(r.uart.baud_log.size() > mark);
  TEST_ASSERT_EQUAL_UINT32(9600, r.uart.baud_log[mark - 1].baud);
  TEST_ASSERT_EQUAL_UINT32(9600, r.hvac.snapshot().baud);
  r.expect_clean();
}

void test_loss_after_silence_and_recovery() {
  Rig r;
  r.connect();
  r.run_for(20 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());

  const uint64_t t0 = r.now();
  r.unit.power_off();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               30 * kSec));
  const uint64_t lost_after = r.sink.links.back().t - t0;
  // Three unanswered requests, 1500 ms each plus the 2000 ms spacing.
  TEST_ASSERT_TRUE(lost_after <= 10 * kSec);
  TEST_ASSERT_TRUE(lost_after >= 3500 * kMs);

  const hvac::Snapshot snap = r.hvac.snapshot();
  TEST_ASSERT_FALSE(snap.link);
  TEST_ASSERT_TRUE(snap.stale);
  TEST_ASSERT_TRUE(snap.settings_valid);
  TEST_ASSERT_EQUAL_FLOAT(r.unit.s.setpoint_c, snap.settings.setpoint_c);
  TEST_ASSERT_EQUAL(static_cast<int>(hvac::State::Connecting),
                    static_cast<int>(snap.state));

  r.run_for(15 * kSec);
  r.unit.power_on();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 2; },
                               60 * kSec));
  TEST_ASSERT_EQUAL_UINT32(3, r.sink.links.size());
  TEST_ASSERT_TRUE(r.sink.links[0].up);
  TEST_ASSERT_FALSE(r.sink.links[1].up);
  TEST_ASSERT_TRUE(r.sink.links[2].up);
  TEST_ASSERT_FALSE(r.hvac.snapshot().stale);
  TEST_ASSERT_EQUAL_UINT32(1, r.hvac.counters().link_losses);
  r.run_for(10 * kSec);
  r.expect_clean();
}

void test_valid_unknown_frames_count_as_liveness() {
  Rig r;
  r.connect();
  r.unit.mute = true;
  const size_t settings_before = r.sink.settings_log.size();
  const uint8_t p[16] = {0x7F};
  for (int i = 0; i < 20; ++i) {
    r.unit.inject_to_host(r.now(),
                          e4m::fakes::cn105_reply::info_reply(0x7F, p));
    r.run_for(3 * kSec);
  }
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  TEST_ASSERT_EQUAL_UINT32(settings_before, r.sink.settings_log.size());
  TEST_ASSERT_TRUE(r.hvac.counters().frames_rx >= 20);
  r.expect_clean();

  // Without them the link goes down.
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               20 * kSec));
}

void test_corrupt_and_garbled_connect_replies_retry() {
  Rig r;
  r.unit.corrupt_replies = 1;
  r.unit.garbage_bytes = 7;
  r.hvac.start(r.now());
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 1; },
                               20 * kSec));
  TEST_ASSERT_EQUAL_UINT32(2, r.connects().size());
  TEST_ASSERT_EQUAL_UINT64(5500 * kMs, r.connects()[1].t);
  TEST_ASSERT_TRUE(r.hvac.counters().decoder.bad_checksum >= 1);
  r.expect_clean();
}

void test_truncated_reply_does_not_wedge_the_decoder() {
  Rig r;
  r.connect();
  r.unit.truncate_replies = 2;
  r.run_for(30 * kSec);
  // Polling carried on: later replies were decoded.
  TEST_ASSERT_TRUE(r.sink.status_log.size() >= 1);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  r.expect_clean();
}

void test_byte_at_a_time_delivery() {
  Rig r;
  r.unit.trickle = true;
  r.connect();
  r.run_for(20 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  TEST_ASSERT_TRUE(r.sink.status_log.size() >= 1);
  r.expect_clean();
}

void test_start_twice_and_commands_before_start() {
  Rig r;
  r.submit(1, patch_power(Power::On));
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.results_for(1));
  TEST_ASSERT_EQUAL(static_cast<int>(CmdResult::Failed),
                    static_cast<int>(r.sink.result_of(1)->r.result));
  TEST_ASSERT_EQUAL(static_cast<int>(CmdReason::Link),
                    static_cast<int>(r.sink.result_of(1)->r.reason));
  TEST_ASSERT_EQUAL_UINT64(kNever, r.hvac.next_due_us());

  r.hvac.start(r.now());
  const uint64_t due = r.hvac.next_due_us();
  r.hvac.start(r.now() + 5 * kSec);  // ignored
  TEST_ASSERT_EQUAL_UINT64(due, r.hvac.next_due_us());

  // While connecting, a command also fails with `link`.
  r.submit(2, patch_power(Power::On));
  TEST_ASSERT_EQUAL(static_cast<int>(CmdReason::Link),
                    static_cast<int>(r.sink.result_of(2)->r.reason));
}

void test_time_never_runs_backwards() {
  Rig r;
  r.connect();
  r.run_for(5 * kSec);
  r.hvac.tick(1 * kSec);  // stale timestamp from a late caller
  TEST_ASSERT_TRUE(r.hvac.connected());
  r.run_for(10 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  r.expect_clean();
}

void test_a_long_stall_of_the_caller_counts_as_silence() {
  Rig r;
  r.connect();
  r.run_for(5 * kSec);
  r.unit.mute = true;
  r.run_for(100 * kMs);
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.link_downs());
  // The glue slept 30 s with the unit silent: one tick sees both the
  // missed reply and 10 s without a valid frame.
  r.clock.advance_us(30 * kSec);
  r.tick();
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.link_downs());
  TEST_ASSERT_TRUE(r.hvac.counters().reply_timeouts <= 1);
  TEST_ASSERT_EQUAL(static_cast<int>(hvac::State::Connecting),
                    static_cast<int>(r.hvac.state()));
}

void run_link_tests() {
  RUN_TEST(test_connect_success_timeline);
  RUN_TEST(test_connect_failure_backoff_and_baud_fallback);
  RUN_TEST(test_fallback_unit_at_9600_connects_and_baud_is_remembered);
  RUN_TEST(test_loss_after_silence_and_recovery);
  RUN_TEST(test_valid_unknown_frames_count_as_liveness);
  RUN_TEST(test_corrupt_and_garbled_connect_replies_retry);
  RUN_TEST(test_truncated_reply_does_not_wedge_the_decoder);
  RUN_TEST(test_byte_at_a_time_delivery);
  RUN_TEST(test_start_twice_and_commands_before_start);
  RUN_TEST(test_time_never_runs_backwards);
  RUN_TEST(test_a_long_stall_of_the_caller_counts_as_silence);
}
