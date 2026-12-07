#include <unity.h>

#include <cmath>
#include <limits>

#include "e4m/cn105/frame.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/ports.hpp"
#include "e4m/units/convert.hpp"
#include "hvac_rig.hpp"
#include "suites.hpp"

using namespace hvactest;

namespace {

const uint8_t kV9[22] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x07, 0x01, 0x1C,
                         0xAD, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                         0x00, 0x00, 0x00, 0x00, 0x00, 0xAD};
const uint8_t kV10[22] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x07, 0x00, 0x00,
                          0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00, 0x00, 0xF7};

template <size_t N>
void expect_bytes(const uint8_t (&want)[N], const HvacFakeUart::Tx& got) {
  TEST_ASSERT_EQUAL_UINT32(N, got.bytes.size());
  TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got.bytes.data(), N);
}

bool remote_active(Rig& r) { return r.hvac.snapshot().status.remote_active; }

}  // namespace

void test_remote_temperature_is_quantised_sent_and_reported() {
  Rig r;
  r.connect();
  r.run_for(2 * kSec);
  const uint64_t t0 = r.now();
  r.remote(22.4f);  // rounds to 22.5
  TEST_ASSERT_TRUE(remote_active(r));
  TEST_ASSERT_TRUE(r.sink.status_log.back().s.remote_active);
  TEST_ASSERT_EQUAL_UINT64(t0, r.sink.status_log.back().t);
  r.run_for(3 * kSec);

  const auto pk = r.remote_packets();
  TEST_ASSERT_EQUAL_UINT32(1, pk.size());
  expect_bytes(kV9, pk[0]);
  TEST_ASSERT_TRUE(r.unit.remote_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(22.5f, *r.unit.remote_c);
  r.expect_clean();
}

void test_remote_temperature_refreshes_every_30_seconds() {
  Rig r;
  r.connect();
  r.remote(21.0f);
  r.run_for(200 * kSec);
  const auto pk = r.remote_packets();
  TEST_ASSERT_TRUE(pk.size() >= 6);
  for (size_t i = 1; i < pk.size(); ++i) {
    const uint64_t d = pk[i].t - pk[i - 1].t;
    TEST_ASSERT_TRUE(d >= 30 * kSec);
    TEST_ASSERT_TRUE(d <= 32500 * kMs);
    TEST_ASSERT_TRUE(pk[i].bytes == pk[0].bytes);
  }
  TEST_ASSERT_TRUE(remote_active(r));
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  r.expect_clean();
}

void test_remote_temperature_times_out_with_the_disable_packet() {
  Rig r;
  r.connect();
  r.remote(21.0f);
  const uint64_t t0 = r.now();
  r.run_for(250 * kSec);
  TEST_ASSERT_TRUE(remote_active(r));
  // A fresh value extends the timeout by a full period.
  r.remote(23.0f);
  const uint64_t t1 = r.now();
  r.run_for(299 * kSec);
  TEST_ASSERT_TRUE(remote_active(r));
  TEST_ASSERT_TRUE(r.unit.remote_c.has_value());
  r.run_for(3 * kSec);

  TEST_ASSERT_FALSE(remote_active(r));
  TEST_ASSERT_FALSE(r.sink.status_log.back().s.remote_active);
  TEST_ASSERT_EQUAL_UINT64(t1 + 300 * kSec, r.sink.status_log.back().t);
  TEST_ASSERT_TRUE(t1 > t0);
  const auto pk = r.remote_packets();
  expect_bytes(kV10, pk.back());
  TEST_ASSERT_TRUE(pk.back().t - (t1 + 300 * kSec) <= 2 * kSec);
  TEST_ASSERT_FALSE(r.unit.remote_c.has_value());

  // And nothing more is sent afterwards.
  const size_t n = r.remote_packets().size();
  r.run_for(120 * kSec);
  TEST_ASSERT_EQUAL_UINT32(n, r.remote_packets().size());
  r.expect_clean();
}

void test_remote_timeout_is_configurable() {
  Rig r;
  r.hvac.set_remote_timeout_s(40);
  r.connect();
  r.remote(21.0f);
  r.run_for(39 * kSec);
  TEST_ASSERT_TRUE(remote_active(r));
  r.run_for(5 * kSec);
  TEST_ASSERT_FALSE(remote_active(r));
  expect_bytes(kV10, r.remote_packets().back());
  r.hvac.set_remote_timeout_s(0);  // clamps to one second
  r.remote(21.0f);
  r.run_for(2 * kSec);
  TEST_ASSERT_FALSE(remote_active(r));
  r.expect_clean();
}

void test_clearing_sends_the_disable_packet_at_once() {
  Rig r;
  r.connect();
  r.remote(22.0f);
  r.run_for(10 * kSec);
  TEST_ASSERT_TRUE(r.unit.remote_c.has_value());
  const uint64_t t0 = r.now();
  r.remote_clear();
  TEST_ASSERT_FALSE(remote_active(r));
  TEST_ASSERT_FALSE(r.sink.status_log.back().s.remote_active);
  r.run_for(3 * kSec);
  const auto pk = r.remote_packets();
  TEST_ASSERT_EQUAL_UINT32(2, pk.size());
  expect_bytes(kV10, pk[1]);
  TEST_ASSERT_TRUE(pk[1].t - t0 <= 2 * kSec);
  TEST_ASSERT_FALSE(r.unit.remote_c.has_value());
  r.run_for(100 * kSec);
  TEST_ASSERT_EQUAL_UINT32(2, r.remote_packets().size());

  // Clearing when nothing is active sends nothing.
  r.remote_clear();
  r.run_for(10 * kSec);
  TEST_ASSERT_EQUAL_UINT32(2, r.remote_packets().size());
  r.expect_clean();
}

void test_remote_value_in_range_is_rounded_to_half_degrees() {
  struct Row {
    float in;
    float want;
  };
  const Row rows[] = {{10.0f, 10.0f}, {10.2f, 10.0f}, {22.74f, 22.5f},
                      {22.76f, 23.0f}, {40.8f, 41.0f}, {41.0f, 41.0f}};
  for (const Row& row : rows) {
    Rig r;
    r.connect();
    r.remote(row.in);
    r.run_for(4 * kSec);
    TEST_ASSERT_TRUE(r.unit.remote_c.has_value());
    TEST_ASSERT_EQUAL_FLOAT(row.want, *r.unit.remote_c);
    TEST_ASSERT_TRUE(remote_active(r));
    TEST_ASSERT_EQUAL_UINT32(0, r.hvac.counters().remote_ignored);
    r.expect_clean();
  }
}

void test_out_of_range_remote_value_is_rejected_and_counted() {
  const float inf = std::numeric_limits<float>::infinity();
  const float bad[] = {9.9f,  41.1f, std::nextafter(10.0f, 0.0f),
                       std::nextafter(41.0f, 100.0f), -127.0f, 0.0f,
                       1000.0f, kNaN, inf, -inf};
  for (const float v : bad) {
    Rig r;
    r.connect();
    r.remote(v);
    r.run_for(10 * kSec);
    TEST_ASSERT_EQUAL_UINT32(0, r.remote_packets().size());
    TEST_ASSERT_FALSE(remote_active(r));
    TEST_ASSERT_EQUAL_UINT32(1, r.hvac.counters().remote_ignored);
    // A valid value afterwards works as usual.
    r.remote(21.0f);
    r.run_for(5 * kSec);
    TEST_ASSERT_TRUE(remote_active(r));
    TEST_ASSERT_EQUAL_FLOAT(21.0f, *r.unit.remote_c);
    TEST_ASSERT_EQUAL_UINT32(1, r.hvac.counters().remote_ignored);
    r.expect_clean();
  }
}

void test_rejected_value_keeps_the_active_one_and_its_deadline() {
  for (const float v : {-127.0f, 1000.0f, kNaN}) {
    Rig r;
    r.connect();
    r.remote(21.0f);
    const uint64_t t0 = r.now();
    r.run_for(200 * kSec);
    r.remote(v);
    r.run_for(99 * kSec);
    TEST_ASSERT_TRUE(remote_active(r));
    TEST_ASSERT_EQUAL_FLOAT(21.0f, *r.unit.remote_c);
    r.run_for(3 * kSec);
    TEST_ASSERT_FALSE(remote_active(r));
    TEST_ASSERT_EQUAL_UINT64(t0 + 300 * kSec, r.sink.status_log.back().t);
    TEST_ASSERT_FALSE(r.unit.remote_c.has_value());
    TEST_ASSERT_EQUAL_UINT32(1, r.hvac.counters().remote_ignored);
    r.expect_clean();
  }
}

void test_rejected_value_does_not_replace_a_pending_command() {
  Rig r;
  r.connect();
  r.run_for(5 * kSec);
  // Both arrive before the machine runs again.
  r.hvac.submit(RemoteTempCmd{CmdOrigin::Mqtt, false, 22.0f});
  r.hvac.submit(RemoteTempCmd{CmdOrigin::Mqtt, false, 1000.0f});
  r.tick();
  r.run_for(5 * kSec);
  TEST_ASSERT_TRUE(remote_active(r));
  TEST_ASSERT_EQUAL_FLOAT(22.0f, *r.unit.remote_c);

  r.hvac.submit(RemoteTempCmd{CmdOrigin::Mqtt, true, 0.0f});
  r.hvac.submit(RemoteTempCmd{CmdOrigin::Mqtt, false, -127.0f});
  r.tick();
  r.run_for(5 * kSec);
  TEST_ASSERT_FALSE(remote_active(r));
  TEST_ASSERT_FALSE(r.unit.remote_c.has_value());
  r.expect_clean();
}

void test_clear_ignores_whatever_value_it_carries() {
  Rig r;
  r.connect();
  r.remote(22.0f);
  r.run_for(5 * kSec);
  r.hvac.submit(RemoteTempCmd{CmdOrigin::Rest, true, kNaN});
  r.tick();
  r.run_for(5 * kSec);
  TEST_ASSERT_FALSE(remote_active(r));
  TEST_ASSERT_EQUAL_UINT32(0, r.hvac.counters().remote_ignored);
  r.expect_clean();
}

void test_chatty_remote_sensor_cannot_starve_polling() {
  Rig r;
  r.connect();
  r.run_for(5 * kSec);
  const uint64_t t0 = r.now();
  for (int i = 0; i < 60; ++i) {
    r.remote(18.0f + static_cast<float>(i % 7));
    r.run_for(1 * kSec);
  }
  const auto pk = r.remote_packets();
  for (size_t i = 1; i < pk.size(); ++i) {
    TEST_ASSERT_TRUE(pk[i].t - pk[i - 1].t >= 5 * kSec);
  }
  size_t infos = 0;
  for (const auto& t : r.uart.tx_log) {
    infos += (t.t >= t0 && t.bytes[1] == 0x42);
  }
  TEST_ASSERT_TRUE(infos >= 20);
  // The unit ends up with the last value.
  r.run_for(6 * kSec);
  TEST_ASSERT_EQUAL_FLOAT(18.0f + static_cast<float>(59 % 7),
                          *r.unit.remote_c);
  r.expect_clean();
}

void test_unanswered_remote_packets_do_not_cost_the_link() {
  Rig r;
  r.connect();
  r.remote(21.0f);
  r.unit.drop_acks = 100000;  // the unit never acknowledges
  r.run_for(250 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, r.sink.links.size());
  TEST_ASSERT_TRUE(r.remote_packets().size() >= 7);
  TEST_ASSERT_TRUE(r.hvac.counters().reply_timeouts >= 7);
  r.expect_clean();
}

void test_remote_value_set_before_the_link_is_sent_once_connected() {
  Rig r;
  r.hvac.start(r.now());
  r.remote(23.5f);
  TEST_ASSERT_TRUE(remote_active(r));
  r.run_for(20 * kSec);
  TEST_ASSERT_TRUE(r.unit.remote_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(23.5f, *r.unit.remote_c);
  r.expect_clean();
}

void test_remote_value_is_fed_again_after_a_reconnect() {
  Rig r;
  r.connect();
  r.remote(22.0f);
  r.run_for(5 * kSec);
  r.unit.power_off();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               30 * kSec));
  r.unit.remote_c.reset();  // the unit forgot it
  r.run_for(10 * kSec);
  r.unit.power_on();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 2; },
                               60 * kSec));
  r.run_for(10 * kSec);
  TEST_ASSERT_TRUE(r.unit.remote_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(22.0f, *r.unit.remote_c);
  r.expect_clean();
}

void test_clear_during_an_outage_is_delivered_after_it() {
  Rig r;
  r.connect();
  r.remote(22.0f);
  r.run_for(5 * kSec);
  TEST_ASSERT_TRUE(r.unit.remote_c.has_value());
  r.unit.power_off();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_downs() == 1; },
                               30 * kSec));
  r.remote_clear();
  r.run_for(5 * kSec);
  r.unit.power_on();
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.link_ups() == 2; },
                               60 * kSec));
  r.run_for(8 * kSec);
  TEST_ASSERT_FALSE(r.unit.remote_c.has_value());
  TEST_ASSERT_FALSE(remote_active(r));
  r.expect_clean();
}

void test_remote_state_does_not_disturb_commands() {
  Rig r;
  r.connect();
  r.remote(21.0f);
  r.run_for(3 * kSec);
  r.submit(1, patch_power(Power::On));
  TEST_ASSERT_TRUE(r.run_until([&] { return r.sink.results_for(1) == 1; },
                               20 * kSec));
  TEST_ASSERT_EQUAL(static_cast<int>(CmdResult::Applied),
                    static_cast<int>(r.sink.result_of(1)->r.result));
  r.run_for(100 * kSec);
  r.expect_clean();
}

void run_remote_tests() {
  RUN_TEST(test_remote_temperature_is_quantised_sent_and_reported);
  RUN_TEST(test_remote_temperature_refreshes_every_30_seconds);
  RUN_TEST(test_remote_temperature_times_out_with_the_disable_packet);
  RUN_TEST(test_remote_timeout_is_configurable);
  RUN_TEST(test_clearing_sends_the_disable_packet_at_once);
  RUN_TEST(test_remote_value_in_range_is_rounded_to_half_degrees);
  RUN_TEST(test_out_of_range_remote_value_is_rejected_and_counted);
  RUN_TEST(test_rejected_value_keeps_the_active_one_and_its_deadline);
  RUN_TEST(test_rejected_value_does_not_replace_a_pending_command);
  RUN_TEST(test_clear_ignores_whatever_value_it_carries);
  RUN_TEST(test_chatty_remote_sensor_cannot_starve_polling);
  RUN_TEST(test_unanswered_remote_packets_do_not_cost_the_link);
  RUN_TEST(test_remote_value_set_before_the_link_is_sent_once_connected);
  RUN_TEST(test_remote_value_is_fed_again_after_a_reconnect);
  RUN_TEST(test_clear_during_an_outage_is_delivered_after_it);
  RUN_TEST(test_remote_state_does_not_disturb_commands);
}
