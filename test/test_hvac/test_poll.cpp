#include <unity.h>

#include "e4m/cn105/frame.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/ports.hpp"
#include "e4m/units/convert.hpp"
#include "hvac_rig.hpp"
#include "suites.hpp"

using namespace hvactest;

namespace {

std::vector<HvacFakeUart::Tx> infos(const Rig& r) {
  std::vector<HvacFakeUart::Tx> v;
  for (const auto& t : r.uart.tx_log) {
    if (t.bytes.size() >= 6 && t.bytes[1] == 0x42) v.push_back(t);
  }
  return v;
}

}  // namespace

void test_polling_rotation_and_gaps() {
  Rig r;
  r.hvac.start(r.now());
  r.run_to(124 * kSec);
  const auto v = infos(r);
  // Connect at 1 s, then one request every 2000 ms from 3 s on.
  TEST_ASSERT_EQUAL_UINT32(61, v.size());
  const uint8_t order[3] = {0x02, 0x03, 0x06};
  for (size_t i = 0; i < v.size(); ++i) {
    TEST_ASSERT_EQUAL_UINT64((3000 + 2000 * i) * kMs, v[i].t);
    TEST_ASSERT_EQUAL_HEX8(order[i % 3], v[i].bytes[5]);
  }
  // 04, 05, 09 are never asked for.
  for (const auto& t : r.uart.tx_log) {
    if (t.bytes[1] != 0x42) continue;
    TEST_ASSERT_TRUE(t.bytes[5] == 0x02 || t.bytes[5] == 0x03 ||
                     t.bytes[5] == 0x06);
  }
  r.expect_clean();
}

void test_status_events_on_change_and_keepalive() {
  Rig r;
  r.unit.room_c = 23.0f;
  r.unit.hz = 30;
  r.unit.operating = true;
  r.connect();
  r.run_for(10 * kSec);
  TEST_ASSERT_TRUE(r.sink.status_log.size() >= 1);
  const HvacStatus& st = r.sink.status_log.back().s;
  TEST_ASSERT_EQUAL_FLOAT(23.0f, st.room_temp_c);
  TEST_ASSERT_TRUE(st.operating);
  TEST_ASSERT_EQUAL_UINT8(30, st.compressor_hz);
  TEST_ASSERT_FALSE(st.remote_active);

  // Unchanged values: only the 60 s keep-alive republishes.
  const size_t before = r.sink.status_log.size();
  r.run_for(50 * kSec);
  TEST_ASSERT_EQUAL_UINT32(before, r.sink.status_log.size());
  r.run_for(30 * kSec);
  TEST_ASSERT_EQUAL_UINT32(before + 1, r.sink.status_log.size());
  const uint64_t gap = r.sink.status_log.back().t -
                       r.sink.status_log[before - 1].t;
  TEST_ASSERT_EQUAL_UINT64(60 * kSec, gap);

  const size_t n = r.sink.status_log.size();
  r.unit.room_c = 24.0f;
  r.unit.hz = 41;
  r.run_for(12 * kSec);
  TEST_ASSERT_TRUE(r.sink.status_log.size() > n);
  TEST_ASSERT_EQUAL_FLOAT(24.0f, r.sink.status_log.back().s.room_temp_c);
  TEST_ASSERT_EQUAL_UINT8(41, r.sink.status_log.back().s.compressor_hz);
  // Settings never changed, so no further settings event.
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.settings_log.size());
  r.expect_clean();
}

void test_room_temp_extended_resolution() {
  Rig r;
  r.unit.ext = true;
  r.unit.room_c = 22.5f;
  r.connect();
  r.run_for(10 * kSec);
  TEST_ASSERT_EQUAL_FLOAT(22.5f, r.hvac.snapshot().status.room_temp_c);
  r.expect_clean();
}

void test_single_lost_reply_does_not_drop_the_link() {
  Rig r;
  r.connect();
  r.unit.drop_replies = 2;
  r.run_for(30 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  TEST_ASSERT_EQUAL_UINT32(2, r.hvac.counters().reply_timeouts);
  // Polling continued with the normal spacing after each timeout.
  r.expect_clean();
}

void test_three_missed_replies_in_a_row_lose_the_link() {
  Rig r;
  r.connect();
  r.run_for(10 * kSec);
  r.unit.drop_replies = 3;
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               20 * kSec));
  TEST_ASSERT_EQUAL_UINT32(3, r.hvac.counters().reply_timeouts);
  // The unit answers again: the machine reconnects on its own.
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 2; },
                               20 * kSec));
  r.expect_clean();
}

void test_late_reply_is_used_and_resets_the_count() {
  Rig r;
  r.connect();
  r.run_for(10 * kSec);
  r.unit.room_c = 27.0f;
  r.unit.delay_replies = 6;
  r.unit.extra_delay_us = 1700 * kMs;  // past the 1500 ms timeout
  r.run_for(40 * kSec);
  // Every request timed out, every reply still arrived: link stays up and
  // the room temperature was learned from a late reply.
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  TEST_ASSERT_TRUE(r.hvac.counters().reply_timeouts >= 3);
  TEST_ASSERT_EQUAL_FLOAT(27.0f, r.hvac.snapshot().status.room_temp_c);
  r.expect_clean();
}

void test_garbage_between_replies_is_ignored() {
  Rig r;
  r.connect();
  for (int i = 0; i < 20; ++i) {
    r.unit.garbage_bytes = 9;
    r.run_for(2 * kSec);
  }
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.settings_log.size());
  r.expect_clean();
}

void test_unmapped_wide_vane_is_counted_not_reported() {
  Rig r;
  r.unit.has_wide_vane = false;
  r.hvac.set_debug_packets(false);
  r.connect();
  r.run_for(120 * kSec);
  const hvac::Counters c = r.hvac.counters();
  TEST_ASSERT_TRUE(c.unmapped_wide_vane >= 10);
  TEST_ASSERT_EQUAL_UINT32(c.unmapped_wide_vane, c.unmapped_fields);
  // One settings event in total, no packet events, the old value is kept.
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.settings_log.size());
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.packets.size());
  TEST_ASSERT_TRUE(r.hvac.snapshot().settings.wide_vane == WideVane::C);
  r.expect_clean();
}

void run_poll_tests() {
  RUN_TEST(test_polling_rotation_and_gaps);
  RUN_TEST(test_status_events_on_change_and_keepalive);
  RUN_TEST(test_room_temp_extended_resolution);
  RUN_TEST(test_single_lost_reply_does_not_drop_the_link);
  RUN_TEST(test_three_missed_replies_in_a_row_lose_the_link);
  RUN_TEST(test_late_reply_is_used_and_resets_the_count);
  RUN_TEST(test_garbage_between_replies_is_ignored);
  RUN_TEST(test_unmapped_wide_vane_is_counted_not_reported);
}
