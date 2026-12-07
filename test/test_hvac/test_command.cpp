#include <unity.h>

#include <cmath>

#include "e4m/cn105/frame.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/ports.hpp"
#include "e4m/units/convert.hpp"
#include "hvac_rig.hpp"
#include "suites.hpp"

using namespace hvactest;

namespace {

bool done(Rig& r, uint32_t id) { return r.sink.results_for(id) >= 1; }

bool wait_result(Rig& r, uint32_t id, uint64_t limit = 30 * kSec) {
  return r.run_until([&] { return done(r, id); }, limit);
}

CmdResult result_of(Rig& r, uint32_t id) {
  return r.sink.result_of(id)->r.result;
}
CmdReason reason_of(Rig& r, uint32_t id) {
  return r.sink.result_of(id)->r.reason;
}

void expect_result(Rig& r, uint32_t id, CmdResult want, CmdReason why) {
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.results_for(id));
  TEST_ASSERT_EQUAL(static_cast<int>(want), static_cast<int>(result_of(r, id)));
  TEST_ASSERT_EQUAL(static_cast<int>(why), static_cast<int>(reason_of(r, id)));
}

template <size_t N>
void expect_bytes(const uint8_t (&want)[N], const HvacFakeUart::Tx& got) {
  TEST_ASSERT_EQUAL_UINT32(N, got.bytes.size());
  TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got.bytes.data(), N);
}

const uint8_t kV4[22] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x0F, 0x00,
                         0x01, 0x03, 0x09, 0x03, 0x00, 0x00, 0x00, 0x00,
                         0x00, 0x00, 0x00, 0x00, 0x00, 0x5E};
const uint8_t kV5[22] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x04, 0x00,
                         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                         0x00, 0x00, 0x00, 0xAD, 0x00, 0xCC};
const uint8_t kV6[22] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x00, 0x01,
                         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                         0x00, 0x00, 0x84, 0x00, 0x00, 0xF8};

}  // namespace

void test_command_applied_end_to_end() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  SettingsPatch p;
  p.power = Power::On;
  p.mode = Mode::Cool;
  p.setpoint_c = 22.0f;
  p.fan = Fan::L2;
  r.submit(1, p);
  TEST_ASSERT_TRUE(wait_result(r, 1));

  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  const auto sets = r.set_packets();
  TEST_ASSERT_EQUAL_UINT32(1, sets.size());
  expect_bytes(kV4, sets[0]);
  TEST_ASSERT_TRUE(r.unit.s.power == Power::On);
  TEST_ASSERT_TRUE(r.unit.s.mode == Mode::Cool);
  TEST_ASSERT_TRUE(r.unit.s.fan == Fan::L2);

  // The reported state follows, and comes before the result.
  const auto& last = r.sink.settings_log.back();
  TEST_ASSERT_TRUE(last.s.power == Power::On && last.s.mode == Mode::Cool);
  TEST_ASSERT_TRUE(last.t <= r.sink.result_of(1)->t);
  // Read-back: the next request after the set is 02, 2000 ms later.
  bool found = false;
  for (const auto& t : r.uart.tx_log) {
    if (t.t > sets[0].t && t.bytes[1] == 0x42) {
      TEST_ASSERT_EQUAL_HEX8(0x02, t.bytes[5]);
      TEST_ASSERT_EQUAL_UINT64(sets[0].t + 2000 * kMs, t.t);
      found = true;
      break;
    }
  }
  TEST_ASSERT_TRUE(found);
  r.run_for(30 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.set_packets().size());
  r.expect_clean();
}

void test_three_queued_commands_merge_into_one_packet() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.hvac.submit(HvacSetCmd{1, CmdOrigin::Rest, patch_power(Power::On)});
  r.hvac.submit(HvacSetCmd{2, CmdOrigin::Mqtt, patch_temp(25.0f)});
  SettingsPatch third = patch_temp(26.0f);
  third.fan = Fan::L3;
  r.hvac.submit(HvacSetCmd{3, CmdOrigin::Ui, third});
  r.tick();
  TEST_ASSERT_TRUE(wait_result(r, 3));

  const auto sets = r.set_packets();
  TEST_ASSERT_EQUAL_UINT32(1, sets.size());
  // power | temperature | fan; latest setpoint (26 C) wins.
  TEST_ASSERT_EQUAL_HEX8(0x0D, sets[0].bytes[6]);
  TEST_ASSERT_EQUAL_HEX8(0x01, sets[0].bytes[8]);
  TEST_ASSERT_EQUAL_HEX8(31 - 26, sets[0].bytes[10]);
  TEST_ASSERT_EQUAL_HEX8(0x05, sets[0].bytes[11]);
  for (uint32_t id = 1; id <= 3; ++id) {
    expect_result(r, id, CmdResult::Applied, CmdReason::None);
  }
  r.expect_clean();
}

void test_commands_queued_behind_a_busy_transaction_merge() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.submit(10, patch_mode(Mode::Cool));
  r.run_for(500 * kMs);
  TEST_ASSERT_FALSE(done(r, 10));
  r.submit(11, patch_power(Power::On));
  r.submit(12, patch_temp(20.0f));
  r.submit(13, patch_temp(21.0f));
  TEST_ASSERT_TRUE(wait_result(r, 13));
  TEST_ASSERT_TRUE(done(r, 10));

  const auto sets = r.set_packets();
  TEST_ASSERT_EQUAL_UINT32(2, sets.size());
  TEST_ASSERT_EQUAL_HEX8(0x02, sets[0].bytes[6]);
  TEST_ASSERT_EQUAL_HEX8(0x05, sets[1].bytes[6]);
  TEST_ASSERT_EQUAL_HEX8(31 - 21, sets[1].bytes[10]);
  for (uint32_t id : {10u, 11u, 12u, 13u}) {
    expect_result(r, id, CmdResult::Applied, CmdReason::None);
  }
  r.expect_clean();
}

void test_lost_ack_is_retried_once() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.unit.drop_acks = 1;
  r.submit(1, patch_power(Power::On));
  TEST_ASSERT_TRUE(wait_result(r, 1));

  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  const auto sets = r.set_packets();
  TEST_ASSERT_EQUAL_UINT32(2, sets.size());
  TEST_ASSERT_EQUAL_UINT64(sets[0].t + 1500 * kMs, sets[1].t);
  TEST_ASSERT_TRUE(sets[0].bytes == sets[1].bytes);
  r.expect_clean();
}

void test_two_lost_acks_fail_with_timeout_and_state_still_converges() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.unit.drop_acks = 2;
  r.submit(1, patch_power(Power::On));
  TEST_ASSERT_TRUE(wait_result(r, 1));

  expect_result(r, 1, CmdResult::Failed, CmdReason::Timeout);
  const auto sets = r.set_packets();
  TEST_ASSERT_EQUAL_UINT32(2, sets.size());
  TEST_ASSERT_EQUAL_UINT64(sets[0].t + 3000 * kMs, r.sink.result_of(1)->t);
  // The unit did apply it: polling reports the truth without a new command.
  r.run_for(10 * kSec);
  TEST_ASSERT_TRUE(r.sink.settings_log.back().s.power == Power::On);
  TEST_ASSERT_EQUAL_UINT32(2, r.set_packets().size());
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  r.expect_clean();
}

void test_mismatch_resends_only_the_missing_fields_then_fails() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.unit.ignore_mask = 0x08;  // never applies the fan
  SettingsPatch p = patch_power(Power::On);
  p.fan = Fan::L3;
  r.submit(1, p);
  TEST_ASSERT_TRUE(wait_result(r, 1));

  expect_result(r, 1, CmdResult::Failed, CmdReason::Mismatch);
  const auto sets = r.set_packets();
  TEST_ASSERT_EQUAL_UINT32(3, sets.size());
  TEST_ASSERT_EQUAL_HEX8(0x09, sets[0].bytes[6]);
  TEST_ASSERT_EQUAL_HEX8(0x08, sets[1].bytes[6]);
  TEST_ASSERT_EQUAL_HEX8(0x08, sets[2].bytes[6]);
  TEST_ASSERT_EQUAL_HEX8(0x00, sets[1].bytes[8]);  // power not repeated
  TEST_ASSERT_TRUE(r.unit.s.power == Power::On);
  TEST_ASSERT_EQUAL_UINT32(2, r.hvac.counters().mismatch_resends);
  r.run_for(30 * kSec);
  TEST_ASSERT_EQUAL_UINT32(3, r.set_packets().size());
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.results_for(1));
  r.expect_clean();
}

void test_unit_that_acks_but_ignores_everything_fails_with_mismatch() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.unit.apply_sets = false;
  SettingsPatch p = patch_temp(25.0f);
  p.mode = Mode::Heat;
  r.submit(1, p);
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Failed, CmdReason::Mismatch);
  TEST_ASSERT_EQUAL_UINT32(3, r.set_packets().size());
  r.expect_clean();
}

void test_mismatch_that_heals_on_resend_is_applied() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.unit.ignore_mask = 0x08;
  SettingsPatch p = patch_power(Power::On);
  p.fan = Fan::L3;
  r.submit(1, p);
  r.run_until([&] { return r.set_packets().size() == 1; }, 5 * kSec);
  r.run_for(500 * kMs);
  r.unit.ignore_mask = 0;
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  TEST_ASSERT_EQUAL_UINT32(2, r.set_packets().size());
  TEST_ASSERT_TRUE(r.unit.s.fan == Fan::L3);
  r.expect_clean();
}

void test_unit_without_wide_vane_cannot_apply_it() {
  Rig r;
  r.unit.has_wide_vane = false;
  r.connect();
  r.run_for(1 * kSec);
  SettingsPatch p;
  p.wide_vane = WideVane::R;
  r.submit(1, p);
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Failed, CmdReason::Mismatch);
  r.expect_clean();
}

void test_rejected_commands_never_reach_the_wire() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  struct Row {
    uint32_t id;
    SettingsPatch patch;
    CmdReason why;
  };
  SettingsPatch bad_mode;
  bad_mode.mode = static_cast<Mode>(42);
  SettingsPatch bad_fan = patch_power(Power::On);
  bad_fan.fan = static_cast<Fan>(99);
  const Row rows[] = {
      {1, patch_temp(15.0f), CmdReason::Range},
      {2, patch_temp(32.0f), CmdReason::Range},
      {3, patch_temp(kNaN), CmdReason::Invalid},
      {4, SettingsPatch{}, CmdReason::Invalid},
      {5, bad_mode, CmdReason::Invalid},
      {6, bad_fan, CmdReason::Invalid},
  };
  for (const Row& row : rows) {
    const size_t before = r.sink.results.size();
    r.submit(row.id, row.patch);
    // Synchronous: the result is there before any time passes.
    TEST_ASSERT_EQUAL_UINT32(before + 1, r.sink.results.size());
    TEST_ASSERT_EQUAL_UINT64(r.now(), r.sink.results.back().t);
    expect_result(r, row.id, CmdResult::Rejected, row.why);
  }
  r.run_for(30 * kSec);
  TEST_ASSERT_EQUAL_UINT32(0, r.set_packets().size());
  TEST_ASSERT_EQUAL_UINT32(6, r.sink.results.size());
  r.expect_clean();
}

void test_limits_bound_the_setpoint() {
  Rig r;
  Limits l;
  l.min_c = 20;
  l.max_c = 26;
  r.hvac.set_limits(l);
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_temp(19.0f));
  r.submit(2, patch_temp(27.0f));
  expect_result(r, 1, CmdResult::Rejected, CmdReason::Range);
  expect_result(r, 2, CmdResult::Rejected, CmdReason::Range);
  r.submit(3, patch_temp(20.0f));
  TEST_ASSERT_TRUE(wait_result(r, 3));
  expect_result(r, 3, CmdResult::Applied, CmdReason::None);
  r.submit(4, patch_temp(26.0f));
  TEST_ASSERT_TRUE(wait_result(r, 4));
  expect_result(r, 4, CmdResult::Applied, CmdReason::None);
  TEST_ASSERT_EQUAL_FLOAT(26.0f, r.unit.s.setpoint_c);
  r.expect_clean();
}

void test_heat_unsupported_is_rejected_and_other_modes_work() {
  Rig r;
  Limits l;
  l.heat_supported = false;
  r.hvac.set_limits(l);
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_mode(Mode::Heat));
  expect_result(r, 1, CmdResult::Rejected, CmdReason::Unsupported);
  SettingsPatch mixed = patch_power(Power::On);
  mixed.mode = Mode::Heat;
  r.submit(2, mixed);
  expect_result(r, 2, CmdResult::Rejected, CmdReason::Unsupported);
  r.run_for(10 * kSec);
  TEST_ASSERT_EQUAL_UINT32(0, r.set_packets().size());
  TEST_ASSERT_TRUE(r.unit.s.power == Power::Off);

  r.submit(3, patch_mode(Mode::Dry));
  TEST_ASSERT_TRUE(wait_result(r, 3));
  expect_result(r, 3, CmdResult::Applied, CmdReason::None);

  // Allowed again after the limits change.
  l.heat_supported = true;
  r.hvac.set_limits(l);
  r.submit(4, patch_mode(Mode::Heat));
  TEST_ASSERT_TRUE(wait_result(r, 4));
  expect_result(r, 4, CmdResult::Applied, CmdReason::None);
  r.expect_clean();
}

void test_link_down_fails_with_link_and_pending_commands_too() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_power(Power::On));
  r.run_until([&] { return r.set_packets().size() == 1; }, 5 * kSec);
  r.run_for(500 * kMs);  // ack received, waiting for the read-back
  r.submit(2, patch_fan(Fan::L4));  // queued behind it
  TEST_ASSERT_FALSE(done(r, 1));
  r.unit.power_off();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               30 * kSec));
  expect_result(r, 1, CmdResult::Failed, CmdReason::Link);
  expect_result(r, 2, CmdResult::Failed, CmdReason::Link);
  TEST_ASSERT_EQUAL_UINT64(r.sink.links.back().t, r.sink.result_of(1)->t);

  // Not queued across the outage.
  r.submit(3, patch_power(Power::Off));
  expect_result(r, 3, CmdResult::Failed, CmdReason::Link);
  r.unit.power_on();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 2; },
                               60 * kSec));
  r.run_for(30 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.set_packets().size());
  TEST_ASSERT_EQUAL_UINT32(3, r.sink.results.size());
  r.expect_clean();
}

void test_commands_before_the_first_settings_reply_are_held() {
  Rig r;
  r.hvac.start(r.now());
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 1; },
                               5 * kSec));
  TEST_ASSERT_TRUE(r.sink.settings_log.empty());
  SettingsPatch p = patch_power(Power::On);
  p.mode = Mode::Cool;
  r.submit(1, p);
  TEST_ASSERT_FALSE(done(r, 1));
  TEST_ASSERT_TRUE(wait_result(r, 1));

  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  TEST_ASSERT_EQUAL_UINT32(1, r.set_packets().size());
  TEST_ASSERT_TRUE(r.set_packets()[0].t > r.sink.settings_log[0].t);
  TEST_ASSERT_TRUE(r.unit.s.power == Power::On);
  r.expect_clean();
}

void test_held_commands_fail_with_link_when_the_link_drops_first() {
  Rig r;
  r.hvac.start(r.now());
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 1; },
                               5 * kSec));
  r.submit(1, patch_power(Power::On));
  r.submit(2, patch_fan(Fan::L1));
  r.unit.power_off();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               30 * kSec));
  expect_result(r, 1, CmdResult::Failed, CmdReason::Link);
  expect_result(r, 2, CmdResult::Failed, CmdReason::Link);
  TEST_ASSERT_EQUAL_UINT32(0, r.set_packets().size());
  r.expect_clean();
}

void test_a_command_held_over_the_first_reply_sees_the_extended_latch() {
  Rig r;
  r.unit.ext = true;
  Limits l;
  l.step = 0.5f;
  r.hvac.set_limits(l);
  r.hvac.start(r.now());
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 1; },
                               5 * kSec));
  r.submit(1, patch_temp(22.5f));
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  TEST_ASSERT_EQUAL_FLOAT(22.5f, r.unit.s.setpoint_c);
  expect_bytes(kV5, r.set_packets()[0]);
  r.expect_clean();
}

void test_queue_holds_eight_and_refuses_the_ninth() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_power(Power::On));  // now in flight
  for (uint32_t id = 2; id <= 9; ++id) {
    r.submit(id, patch_temp(static_cast<float>(14 + id)));
  }
  r.submit(10, patch_fan(Fan::L2));
  expect_result(r, 10, CmdResult::Failed, CmdReason::Timeout);
  TEST_ASSERT_EQUAL_UINT32(1, r.hvac.counters().queue_overflows);
  TEST_ASSERT_TRUE(wait_result(r, 9, 60 * kSec));
  for (uint32_t id = 1; id <= 9; ++id) {
    expect_result(r, id, CmdResult::Applied, CmdReason::None);
  }
  TEST_ASSERT_EQUAL_UINT32(2, r.set_packets().size());
  TEST_ASSERT_EQUAL_FLOAT(23.0f, r.unit.s.setpoint_c);
  TEST_ASSERT_EQUAL_UINT32(10, r.sink.results.size());
  r.expect_clean();
}

void test_non_integer_setpoint_on_legacy_unit_settles_without_resends() {
  // Regression for the legacy resend loop (H-11).
  Rig r;
  Limits l;
  l.step = 0.5f;
  r.hvac.set_limits(l);
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_temp(22.5f));
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  r.run_for(120 * kSec);

  const auto sets = r.set_packets();
  TEST_ASSERT_EQUAL_UINT32(1, sets.size());
  TEST_ASSERT_EQUAL_HEX8(31 - 23, sets[0].bytes[10]);  // whole degrees only
  TEST_ASSERT_EQUAL_HEX8(0x00, sets[0].bytes[19]);
  TEST_ASSERT_EQUAL_FLOAT(23.0f, r.unit.s.setpoint_c);
  TEST_ASSERT_EQUAL_FLOAT(23.0f, r.sink.settings_log.back().s.setpoint_c);

  r.submit(2, patch_temp(18.7f));
  TEST_ASSERT_TRUE(wait_result(r, 2));
  expect_result(r, 2, CmdResult::Applied, CmdReason::None);
  r.run_for(60 * kSec);
  TEST_ASSERT_EQUAL_UINT32(2, r.set_packets().size());
  TEST_ASSERT_EQUAL_FLOAT(19.0f, r.unit.s.setpoint_c);
  r.expect_clean();
}

void test_extended_unit_takes_half_degrees_at_offset_19() {
  Rig r;
  r.unit.ext = true;
  Limits l;
  l.step = 0.5f;
  r.hvac.set_limits(l);
  r.connect();
  r.run_for(1 * kSec);
  TEST_ASSERT_TRUE(r.hvac.snapshot().limits.extended);
  r.submit(1, patch_temp(22.5f));
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  expect_bytes(kV5, r.set_packets()[0]);
  TEST_ASSERT_EQUAL_FLOAT(22.5f, r.sink.settings_log.back().s.setpoint_c);

  // With the default 1 C step the same unit still rounds to whole degrees.
  l.step = 1.0f;
  r.hvac.set_limits(l);
  r.submit(2, patch_temp(24.5f));
  TEST_ASSERT_TRUE(wait_result(r, 2));
  TEST_ASSERT_EQUAL_FLOAT(25.0f, r.unit.s.setpoint_c);
  r.expect_clean();
}

void test_wide_vane_adjustment_bit_is_written_when_latched() {
  Rig r;
  r.unit.wide_vane_adj = true;
  r.connect();
  r.run_for(1 * kSec);
  TEST_ASSERT_TRUE(r.hvac.snapshot().wide_vane_adj);
  SettingsPatch p;
  p.wide_vane = WideVane::R;
  r.submit(1, p);
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  expect_bytes(kV6, r.set_packets()[0]);
  TEST_ASSERT_TRUE(r.unit.s.wide_vane == WideVane::R);

  Rig plain;
  plain.connect();
  plain.run_for(1 * kSec);
  TEST_ASSERT_FALSE(plain.hvac.snapshot().wide_vane_adj);
  plain.submit(1, p);
  TEST_ASSERT_TRUE(wait_result(plain, 1));
  TEST_ASSERT_EQUAL_HEX8(0x04, plain.set_packets()[0].bytes[18]);
  plain.expect_clean();
  r.expect_clean();
}

void test_a_command_equal_to_the_current_state_still_completes() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_power(Power::Off));  // the unit is already off
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  r.expect_clean();
}

void test_short_form_ack_is_accepted() {
  Rig r;
  r.unit.ack_long = false;
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_fan(Fan::L4));
  TEST_ASSERT_TRUE(wait_result(r, 1));
  expect_result(r, 1, CmdResult::Applied, CmdReason::None);
  TEST_ASSERT_EQUAL_UINT32(1, r.set_packets().size());
  r.expect_clean();
}

void test_a_stray_ack_is_counted_and_harmless() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.unit.inject_to_host(r.now(), e4m::fakes::cn105_reply::set_ack(true));
  r.run_for(30 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.hvac.counters().stray_acks);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.results.size());
  r.expect_clean();
}

void run_command_tests() {
  RUN_TEST(test_command_applied_end_to_end);
  RUN_TEST(test_three_queued_commands_merge_into_one_packet);
  RUN_TEST(test_commands_queued_behind_a_busy_transaction_merge);
  RUN_TEST(test_lost_ack_is_retried_once);
  RUN_TEST(test_two_lost_acks_fail_with_timeout_and_state_still_converges);
  RUN_TEST(test_mismatch_resends_only_the_missing_fields_then_fails);
  RUN_TEST(test_unit_that_acks_but_ignores_everything_fails_with_mismatch);
  RUN_TEST(test_mismatch_that_heals_on_resend_is_applied);
  RUN_TEST(test_unit_without_wide_vane_cannot_apply_it);
  RUN_TEST(test_rejected_commands_never_reach_the_wire);
  RUN_TEST(test_limits_bound_the_setpoint);
  RUN_TEST(test_heat_unsupported_is_rejected_and_other_modes_work);
  RUN_TEST(test_link_down_fails_with_link_and_pending_commands_too);
  RUN_TEST(test_commands_before_the_first_settings_reply_are_held);
  RUN_TEST(test_held_commands_fail_with_link_when_the_link_drops_first);
  RUN_TEST(test_a_command_held_over_the_first_reply_sees_the_extended_latch);
  RUN_TEST(test_queue_holds_eight_and_refuses_the_ninth);
  RUN_TEST(test_non_integer_setpoint_on_legacy_unit_settles_without_resends);
  RUN_TEST(test_extended_unit_takes_half_degrees_at_offset_19);
  RUN_TEST(test_wide_vane_adjustment_bit_is_written_when_latched);
  RUN_TEST(test_a_command_equal_to_the_current_state_still_completes);
  RUN_TEST(test_short_form_ack_is_accepted);
  RUN_TEST(test_a_stray_ack_is_counted_and_harmless);
}
