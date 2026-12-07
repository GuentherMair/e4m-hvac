#include <unity.h>

#include <cmath>

#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/ports.hpp"
#include "e4m/units/convert.hpp"
#include "hvac_rig.hpp"
#include "suites.hpp"

using namespace hvactest;
namespace reply = e4m::fakes::cn105_reply;

void test_remote_control_change_appears_and_is_not_reverted() {
  // Regression for the legacy 30 s grace revert (H-12).
  Rig r;
  r.connect();
  r.run_for(5 * kSec);
  SettingsPatch user;
  user.power = Power::On;
  user.mode = Mode::Heat;
  user.setpoint_c = 18.0f;
  user.fan = Fan::L4;
  r.unit.user_change(user);
  const uint64_t t0 = r.now();
  r.run_for(120 * kSec);

  TEST_ASSERT_EQUAL_UINT32(2, r.sink.settings_log.size());
  const auto& ev = r.sink.settings_log.back();
  TEST_ASSERT_TRUE(ev.t - t0 <= 7 * kSec);
  TEST_ASSERT_TRUE(ev.s.power == Power::On && ev.s.mode == Mode::Heat);
  TEST_ASSERT_EQUAL_FLOAT(18.0f, ev.s.setpoint_c);
  TEST_ASSERT_TRUE(ev.s.fan == Fan::L4);
  TEST_ASSERT_EQUAL_UINT32(0, r.set_packets().size());
  TEST_ASSERT_TRUE(r.unit.s.mode == Mode::Heat);
  TEST_ASSERT_EQUAL_FLOAT(18.0f, r.unit.s.setpoint_c);
  r.expect_clean();
}

void test_remote_control_change_after_a_command_is_not_reverted() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_temp(24.0f));
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.results_for(1) == 1; },
                               20 * kSec));
  // Inside what used to be the 30 s grace window the user undoes it.
  r.run_for(4 * kSec);
  r.unit.user_change(patch_temp(20.0f));
  // A client that keeps sending other commands must not pin the old value.
  for (uint32_t id = 2; id < 8; ++id) {
    r.run_for(8 * kSec);
    r.submit(id, patch_fan(id % 2 ? Fan::L1 : Fan::L2));
  }
  r.run_for(60 * kSec);
  TEST_ASSERT_EQUAL_FLOAT(20.0f, r.unit.s.setpoint_c);
  TEST_ASSERT_EQUAL_FLOAT(20.0f, r.sink.settings_log.back().s.setpoint_c);
  const auto sets = r.set_packets();
  for (size_t i = 1; i < sets.size(); ++i) {
    TEST_ASSERT_EQUAL_HEX8(0x00, sets[i].bytes[6] & 0x04);  // not again
  }
  r.expect_clean();
}

void test_settings_event_only_when_a_reply_differs() {
  Rig r;
  r.connect();
  r.run_for(60 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.settings_log.size());
  r.unit.user_change(patch_temp(25.0f));
  r.run_for(20 * kSec);
  TEST_ASSERT_EQUAL_UINT32(2, r.sink.settings_log.size());
  r.unit.user_change(patch_temp(25.0f));  // same value again
  r.run_for(20 * kSec);
  TEST_ASSERT_EQUAL_UINT32(2, r.sink.settings_log.size());
  r.expect_clean();
}

void test_snapshot_is_empty_until_the_first_reply() {
  Rig r;
  hvac::Snapshot s = r.hvac.snapshot();
  TEST_ASSERT_FALSE(s.settings_valid);
  TEST_ASSERT_FALSE(s.status_valid);
  TEST_ASSERT_FALSE(s.stale);
  TEST_ASSERT_FALSE(s.link);
  r.hvac.start(r.now());
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 1; },
                               5 * kSec));
  s = r.hvac.snapshot();
  TEST_ASSERT_TRUE(s.link);
  TEST_ASSERT_FALSE(s.settings_valid);
  TEST_ASSERT_TRUE(std::isnan(s.status.room_temp_c));
}

void test_extended_latch_is_sticky_and_announced() {
  Rig r;
  r.connect();
  TEST_ASSERT_FALSE(r.hvac.snapshot().limits.extended);
  const size_t before = r.sink.settings_log.size();
  r.unit.ext = true;  // the unit starts reporting the 0.5 C encoding
  r.run_for(10 * kSec);
  TEST_ASSERT_TRUE(r.hvac.snapshot().limits.extended);
  TEST_ASSERT_TRUE(r.hvac.limits().extended);
  // Same setpoint, but the latch change is still published once.
  TEST_ASSERT_EQUAL_UINT32(before + 1, r.sink.settings_log.size());
  r.unit.ext = false;
  r.run_for(20 * kSec);
  TEST_ASSERT_TRUE(r.hvac.snapshot().limits.extended);
  TEST_ASSERT_EQUAL_UINT32(before + 1, r.sink.settings_log.size());
  r.expect_clean();
}

void test_extended_latch_reaches_the_sink_before_the_settings_event() {
  Rig r;
  r.connect();
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.extended_log.size());
  const size_t before = r.sink.settings_log.size();
  r.unit.ext = true;
  r.run_for(10 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.extended_log.size());
  TEST_ASSERT_TRUE(r.sink.extended_log[0].on);
  // The glue stores the latch first, so a reader woken by the settings event
  // already sees it.
  TEST_ASSERT_EQUAL_UINT32(before, r.sink.extended_log[0].settings_seen);
  TEST_ASSERT_EQUAL_UINT32(before + 1, r.sink.settings_log.size());
  r.unit.ext = false;
  r.run_for(20 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.extended_log.size());
  r.expect_clean();
}

void test_extended_latch_does_not_overwrite_configured_limits() {
  Rig r;
  r.unit.ext = true;
  Limits l;
  l.min_c = 18;
  l.max_c = 28;
  l.step = 0.5f;
  l.heat_supported = false;
  r.hvac.set_limits(l);
  r.connect();
  const Limits got = r.hvac.snapshot().limits;
  TEST_ASSERT_EQUAL_UINT8(18, got.min_c);
  TEST_ASSERT_EQUAL_UINT8(28, got.max_c);
  TEST_ASSERT_EQUAL_FLOAT(0.5f, got.step);
  TEST_ASSERT_FALSE(got.heat_supported);
  TEST_ASSERT_TRUE(got.extended);
}

void test_wide_vane_adjustment_follows_every_reply() {
  Rig r;
  r.unit.wide_vane_adj = true;
  r.connect();
  TEST_ASSERT_TRUE(r.hvac.snapshot().wide_vane_adj);
  r.unit.wide_vane_adj = false;
  r.run_for(10 * kSec);
  TEST_ASSERT_FALSE(r.hvac.snapshot().wide_vane_adj);
}

void test_isee_is_reported_read_only() {
  Rig r;
  r.unit.s.isee = true;
  r.unit.s.mode = Mode::Cool;
  r.connect();
  TEST_ASSERT_TRUE(r.sink.settings_log[0].s.isee);
  TEST_ASSERT_TRUE(r.sink.settings_log[0].s.mode == Mode::Cool);
  r.run_for(1 * kSec);
  r.submit(1, patch_power(Power::On));
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.results_for(1) == 1; },
                               20 * kSec));
  TEST_ASSERT_TRUE(r.hvac.snapshot().settings.isee);
  r.expect_clean();
}

void test_unmapped_reply_field_keeps_the_previous_value() {
  Rig r;
  r.unit.s.fan = Fan::L3;
  r.connect();
  r.run_for(1 * kSec);
  // A settings reply with the unmapped fan byte 04, as a stray frame.
  uint8_t p[16] = {};
  const auto good = reply::settings_reply({r.unit.s, false, false});
  for (int i = 0; i < 16; ++i) p[i] = good.data[5 + i];
  p[6] = 0x04;
  const uint32_t before = r.hvac.counters().unmapped_fields;
  const size_t events = r.sink.settings_log.size();
  r.unit.inject_to_host(r.now(), reply::wire(cn105::type::kInfoReply, p, 16));
  r.run_for(100 * kMs);
  TEST_ASSERT_EQUAL_UINT32(before + 1, r.hvac.counters().unmapped_fields);
  TEST_ASSERT_TRUE(r.hvac.snapshot().settings.fan == Fan::L3);
  TEST_ASSERT_EQUAL_UINT32(events, r.sink.settings_log.size());
}

void test_a_stale_settings_reply_is_not_the_readback() {
  Rig r;
  r.connect();
  r.run_for(1 * kSec);
  r.submit(1, patch_power(Power::On));
  r.run_until([&] { return r.set_packets().size() == 1; }, 5 * kSec);
  r.run_for(500 * kMs);  // acked, read-back not yet requested
  // A late settings reply from before the change arrives meanwhile.
  HvacSettings old = r.unit.s;
  old.power = Power::Off;
  r.unit.inject_to_host(r.now(), reply::settings_reply({old, false, false}));
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.results_for(1) == 1; },
                               20 * kSec));
  TEST_ASSERT_EQUAL(static_cast<int>(CmdResult::Applied),
                    static_cast<int>(r.sink.result_of(1)->r.result));
  TEST_ASSERT_EQUAL_UINT32(1, r.set_packets().size());
  r.expect_clean();
}

void test_debug_packets_only_when_enabled_and_capped_at_32() {
  Rig r;
  r.connect();
  r.run_for(10 * kSec);
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.packets.size());

  r.hvac.set_debug_packets(true);
  const size_t tx_before = r.uart.tx_log.size();
  r.run_for(10 * kSec);
  size_t tx = 0;
  size_t rx = 0;
  for (const auto& e : r.sink.packets) {
    if (e.p.dir == PacketDir::Tx) {
      TEST_ASSERT_EQUAL_UINT8(22, e.p.len);
      const auto& sent = r.uart.tx_log[tx_before + tx].bytes;
      TEST_ASSERT_EQUAL_UINT64(r.uart.tx_log[tx_before + tx].t, e.p.t_us);
      TEST_ASSERT_EQUAL_HEX8_ARRAY(sent.data(), e.p.data, 22);
      ++tx;
    } else {
      TEST_ASSERT_EQUAL_UINT8(22, e.p.len);
      TEST_ASSERT_EQUAL_HEX8(0xFC, e.p.data[0]);
      TEST_ASSERT_EQUAL_HEX8(0x62, e.p.data[1]);
      ++rx;
    }
  }
  TEST_ASSERT_TRUE(tx >= 4);
  TEST_ASSERT_TRUE(rx >= 4);

  // The unused tail of a short frame is zero, not leftover memory.
  r.sink.packets.clear();
  r.unit.inject_to_host(r.now(), reply::connect_reply());
  r.run_for(100 * kMs);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.packets.size());
  const HvacPacket& cr = r.sink.packets[0].p;
  TEST_ASSERT_EQUAL_UINT8(7, cr.len);
  for (int i = 7; i < 32; ++i) TEST_ASSERT_EQUAL_HEX8(0, cr.data[i]);

  // A maximal 38-byte frame is cut to the 32 bytes the event can carry.
  r.sink.packets.clear();
  uint8_t big[32] = {0x7F};
  for (int i = 1; i < 32; ++i) big[i] = static_cast<uint8_t>(i);
  const auto w = reply::wire(cn105::type::kInfoReply, big, 32);
  TEST_ASSERT_EQUAL_UINT8(38, w.len);
  r.unit.inject_to_host(r.now(), w);
  r.run_for(300 * kMs);
  bool seen = false;
  for (const auto& e : r.sink.packets) {
    if (e.p.dir == PacketDir::Rx && e.p.data[5] == 0x7F) {
      TEST_ASSERT_EQUAL_UINT8(32, e.p.len);
      TEST_ASSERT_EQUAL_HEX8_ARRAY(w.data.data(), e.p.data, 32);
      seen = true;
    }
  }
  TEST_ASSERT_TRUE(seen);

  r.hvac.set_debug_packets(false);
  r.sink.packets.clear();
  r.run_for(10 * kSec);
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.packets.size());
  r.expect_clean();
}

void run_state_tests() {
  RUN_TEST(test_remote_control_change_appears_and_is_not_reverted);
  RUN_TEST(test_remote_control_change_after_a_command_is_not_reverted);
  RUN_TEST(test_settings_event_only_when_a_reply_differs);
  RUN_TEST(test_snapshot_is_empty_until_the_first_reply);
  RUN_TEST(test_extended_latch_is_sticky_and_announced);
  RUN_TEST(test_extended_latch_reaches_the_sink_before_the_settings_event);
  RUN_TEST(test_extended_latch_does_not_overwrite_configured_limits);
  RUN_TEST(test_wide_vane_adjustment_follows_every_reply);
  RUN_TEST(test_isee_is_reported_read_only);
  RUN_TEST(test_unmapped_reply_field_keeps_the_previous_value);
  RUN_TEST(test_a_stale_settings_reply_is_not_the_readback);
  RUN_TEST(test_debug_packets_only_when_enabled_and_capped_at_32);
}
