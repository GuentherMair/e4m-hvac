#include <unity.h>

#include <cstring>
#include <vector>

#include "e4m/cn105/frame.hpp"
#include "e4m/hvac/ports.hpp"
#include "e4m/ports.hpp"
#include "fake_clock.hpp"
#include "hvac_fake_unit.hpp"
#include "suites.hpp"

// The fake heat pump itself is checked against the golden vectors of the
// protocol document, so the host tests can trust what it answers.
using namespace e4m;
using e4m::fakes::HvacFakeUart;
using e4m::fakes::HvacFakeUnit;

namespace {

constexpr uint64_t kSec = 1000000;

struct Wire {
  e4m::fakes::FakeClock clock;
  HvacFakeUnit unit;
  HvacFakeUart uart{unit, clock};

  Wire() { uart.set_baud(2400); }

  std::vector<uint8_t> ask(const uint8_t* d, size_t n) {
    uart.write(d, n);
    clock.advance_us(1 * kSec);
    std::vector<uint8_t> out;
    uint8_t buf[64];
    for (size_t k; (k = uart.read(buf, sizeof buf)) > 0;) {
      out.insert(out.end(), buf, buf + k);
    }
    return out;
  }
  template <size_t N>
  std::vector<uint8_t> ask(const uint8_t (&d)[N]) {
    return ask(d, N);
  }
  void connect();
};

const uint8_t V1[] = {0xFC, 0x5A, 0x01, 0x30, 0x02, 0xCA, 0x01, 0xA8};
const uint8_t V2[] = {0xFC, 0x42, 0x01, 0x30, 0x10, 0x02, 0, 0, 0, 0, 0,
                      0,    0,    0,    0,    0,    0,    0, 0, 0, 0, 0x7B};
const uint8_t V3[] = {0xFC, 0x42, 0x01, 0x30, 0x10, 0x03, 0, 0, 0, 0, 0,
                      0,    0,    0,    0,    0,    0,    0, 0, 0, 0, 0x7A};
const uint8_t V4[] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x0F, 0x00,
                      0x01, 0x03, 0x09, 0x03, 0x00, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x5E};
const uint8_t V5[] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x04, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0xAD, 0x00, 0xCC};
const uint8_t V6[] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x00, 0x01,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x84, 0x00, 0x00, 0xF8};
const uint8_t V7[] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x01, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x7C};
const uint8_t V8[] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x10, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x66};
const uint8_t V9[] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x07, 0x01, 0x1C,
                      0xAD, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0xAD};
const uint8_t V10[] = {0xFC, 0x41, 0x01, 0x30, 0x10, 0x07, 0x00, 0x00,
                       0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                       0x00, 0x00, 0x00, 0x00, 0x00, 0xF7};

const uint8_t R1[] = {0xFC, 0x7A, 0x01, 0x30, 0x01, 0x00, 0x54};
const uint8_t R2[] = {0xFC, 0x62, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00,
                      0x01, 0x03, 0x09, 0x03, 0x00, 0x00, 0x00, 0x03,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x48};
const uint8_t R3[] = {0xFC, 0x62, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00,
                      0x01, 0x10, 0x00, 0x00, 0x07, 0x00, 0x00, 0x83,
                      0xAD, 0x00, 0x00, 0x00, 0x00, 0x13};
const uint8_t R4[] = {0xFC, 0x62, 0x01, 0x30, 0x10, 0x03, 0x00, 0x00,
                      0x0C, 0x00, 0x00, 0xAD, 0x00, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0xA1};
const uint8_t R5[] = {0xFC, 0x62, 0x01, 0x30, 0x10, 0x03, 0x00, 0x00,
                      0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x4E};
const uint8_t R6[] = {0xFC, 0x62, 0x01, 0x30, 0x10, 0x06, 0x00, 0x00,
                      0x1E, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x38};
const uint8_t R7[] = {0xFC, 0x62, 0x01, 0x30, 0x10, 0x05, 0x00, 0x00,
                      0x03, 0x06, 0x0C, 0x03, 0x09, 0x00, 0x00, 0x00,
                      0x00, 0x00, 0x00, 0x00, 0x00, 0x37};

template <size_t N>
void expect(const uint8_t (&want)[N], const std::vector<uint8_t>& got) {
  TEST_ASSERT_EQUAL_UINT32(N, got.size());
  TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got.data(), N);
}

void Wire::connect() { ask(V1); }

}  // namespace

void test_fake_unit_connect_reply_is_r1() {
  Wire w;
  expect(R1, w.ask(V1));
}

void test_fake_unit_info_replies_match_the_golden_vectors() {
  Wire w;
  w.connect();
  w.unit.s = {Power::On, Mode::Cool, 22.0f, Fan::L2, Vane::Auto, WideVane::C,
              false};
  expect(R2, w.ask(V2));

  w.unit.ext = true;
  w.unit.wide_vane_adj = true;
  w.unit.s = {Power::On, Mode::Auto, 22.5f, Fan::Auto, Vane::Swing,
              WideVane::C, true};
  expect(R3, w.ask(V2));

  w.unit.room_c = 22.5f;
  expect(R4, w.ask(V3));
  w.unit.ext = false;
  w.unit.room_c = 22.0f;
  expect(R5, w.ask(V3));

  w.unit.hz = 30;
  w.unit.operating = true;
  uint8_t req[22] = {0xFC, 0x42, 0x01, 0x30, 0x10, 0x06};
  req[21] = cn105::checksum(req, 21);
  expect(R6, w.ask(req));
  req[5] = 0x05;
  req[21] = cn105::checksum(req, 21);
  expect(R7, w.ask(req));

  // 04 and 09 answer with some 16 bytes; anything else stays silent.
  for (uint8_t t : {0x04, 0x09}) {
    req[5] = t;
    req[21] = cn105::checksum(req, 21);
    const auto got = w.ask(req);
    TEST_ASSERT_EQUAL_UINT32(22, got.size());
    TEST_ASSERT_EQUAL_HEX8(0x62, got[1]);
    TEST_ASSERT_EQUAL_HEX8(t, got[5]);
  }
  req[5] = 0x20;
  req[21] = cn105::checksum(req, 21);
  TEST_ASSERT_EQUAL_UINT32(0, w.ask(req).size());
}

void test_fake_unit_without_wide_vane_reads_zero() {
  Wire w;
  w.connect();
  w.unit.has_wide_vane = false;
  const auto got = w.ask(V2);
  TEST_ASSERT_EQUAL_UINT32(22, got.size());
  TEST_ASSERT_EQUAL_HEX8(0x00, got[15]);
  TEST_ASSERT_EQUAL_HEX8(cn105::checksum(got.data(), 21), got[21]);
}

void test_fake_unit_applies_flagged_fields_and_acks() {
  Wire w;
  w.connect();
  const auto ack = w.ask(V4);
  TEST_ASSERT_EQUAL_UINT32(22, ack.size());
  TEST_ASSERT_EQUAL_HEX8(0x61, ack[1]);
  TEST_ASSERT_TRUE(w.unit.s.power == Power::On);
  TEST_ASSERT_TRUE(w.unit.s.mode == Mode::Cool);
  TEST_ASSERT_EQUAL_FLOAT(22.0f, w.unit.s.setpoint_c);
  TEST_ASSERT_TRUE(w.unit.s.fan == Fan::L2);

  w.ask(V7);  // power off only: nothing else moves
  TEST_ASSERT_TRUE(w.unit.s.power == Power::Off);
  TEST_ASSERT_TRUE(w.unit.s.mode == Mode::Cool);
  TEST_ASSERT_TRUE(w.unit.s.fan == Fan::L2);
  w.ask(V8);
  TEST_ASSERT_TRUE(w.unit.s.vane == Vane::Swing);
  TEST_ASSERT_TRUE(w.unit.s.fan == Fan::L2);

  w.unit.ext = true;
  w.ask(V5);
  TEST_ASSERT_EQUAL_FLOAT(22.5f, w.unit.s.setpoint_c);
  TEST_ASSERT_EQUAL_UINT32(4, w.unit.set_packets);
}

void test_fake_unit_wide_vane_needs_the_adjustment_bit() {
  Wire w;
  w.connect();
  w.unit.wide_vane_adj = true;
  uint8_t plain[22];
  std::memcpy(plain, V6, sizeof plain);
  plain[18] = 0x04;
  plain[21] = cn105::checksum(plain, 21);
  w.ask(plain);
  TEST_ASSERT_TRUE(w.unit.s.wide_vane == WideVane::C);  // ignored
  w.ask(V6);
  TEST_ASSERT_TRUE(w.unit.s.wide_vane == WideVane::R);
}

void test_fake_unit_legacy_unit_misreads_an_extended_packet() {
  Wire w;
  w.connect();
  w.ask(V5);  // offset 10 is 00: a legacy unit reads 31 C
  TEST_ASSERT_EQUAL_FLOAT(31.0f, w.unit.s.setpoint_c);
}

void test_fake_unit_remote_temperature_packets() {
  Wire w;
  w.connect();
  const auto ack = w.ask(V9);
  TEST_ASSERT_EQUAL_HEX8(0x61, ack[1]);
  TEST_ASSERT_TRUE(w.unit.remote_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(22.5f, *w.unit.remote_c);
  w.ask(V10);
  TEST_ASSERT_FALSE(w.unit.remote_c.has_value());
  TEST_ASSERT_EQUAL_UINT32(0, w.unit.bad_remote);
  TEST_ASSERT_EQUAL_UINT32(2, w.unit.remote_log.size());
}

void test_fake_unit_stays_silent_on_bad_input() {
  Wire w;
  w.connect();
  uint8_t bad[22];
  std::memcpy(bad, V2, sizeof bad);
  bad[21] ^= 1;
  TEST_ASSERT_EQUAL_UINT32(0, w.ask(bad).size());
  std::memcpy(bad, V2, sizeof bad);
  bad[3] = 0x31;
  bad[21] = cn105::checksum(bad, 21);
  TEST_ASSERT_EQUAL_UINT32(0, w.ask(bad).size());
  std::memcpy(bad, V2, sizeof bad);
  bad[1] = 0x4F;  // unknown type
  bad[21] = cn105::checksum(bad, 21);
  TEST_ASSERT_EQUAL_UINT32(0, w.ask(bad).size());

  // Info before the handshake is ignored; wrong baud and power loss too.
  Wire cold;
  TEST_ASSERT_EQUAL_UINT32(0, cold.ask(V2).size());
  Wire off;
  off.connect();
  off.unit.power_off();
  TEST_ASSERT_EQUAL_UINT32(0, off.ask(V2).size());
  off.unit.power_on();
  TEST_ASSERT_EQUAL_UINT32(0, off.ask(V2).size());  // needs a new handshake
  TEST_ASSERT_EQUAL_UINT32(7, off.ask(V1).size());
  TEST_ASSERT_EQUAL_UINT32(22, off.ask(V2).size());

  Wire slow;
  slow.unit.baud = 9600;
  TEST_ASSERT_EQUAL_UINT32(0, slow.ask(V1).size());
  slow.uart.set_baud(9600);
  TEST_ASSERT_EQUAL_UINT32(7, slow.ask(V1).size());
}

void test_fake_unit_reply_faults() {
  Wire w;
  w.connect();
  w.unit.drop_replies = 1;
  TEST_ASSERT_EQUAL_UINT32(0, w.ask(V2).size());
  TEST_ASSERT_EQUAL_UINT32(22, w.ask(V2).size());

  w.unit.corrupt_replies = 1;
  const auto bad = w.ask(V2);
  TEST_ASSERT_EQUAL_UINT32(22, bad.size());
  TEST_ASSERT_TRUE(cn105::checksum(bad.data(), 21) != bad[21]);

  w.unit.truncate_replies = 1;
  TEST_ASSERT_TRUE(w.ask(V2).size() < 22);

  w.unit.garbage_bytes = 5;
  TEST_ASSERT_EQUAL_UINT32(27, w.ask(V2).size());

  w.unit.drop_acks = 1;
  TEST_ASSERT_EQUAL_UINT32(0, w.ask(V7).size());
  TEST_ASSERT_TRUE(w.unit.s.power == Power::Off);  // still applied
  TEST_ASSERT_EQUAL_UINT32(22, w.ask(V7).size());

  w.unit.apply_sets = false;
  w.unit.s.power = Power::Off;
  w.ask(V4);
  TEST_ASSERT_TRUE(w.unit.s.power == Power::Off);
  w.unit.apply_sets = true;
  w.unit.ignore_mask = 0x01;
  w.ask(V4);
  TEST_ASSERT_TRUE(w.unit.s.power == Power::Off);
  TEST_ASSERT_TRUE(w.unit.s.mode == Mode::Cool);

  w.unit.ack_long = false;
  TEST_ASSERT_EQUAL_UINT32(7, w.ask(V7).size());
}

void test_fake_unit_reply_timing_and_user_change() {
  Wire w;
  w.connect();
  w.unit.reply_delay_us = 800 * 1000;
  w.uart.write(V2, sizeof V2);
  w.clock.advance_us(600 * 1000);
  uint8_t buf[64];
  TEST_ASSERT_EQUAL_UINT32(0, w.uart.read(buf, sizeof buf));
  w.clock.advance_us(600 * 1000);
  TEST_ASSERT_EQUAL_UINT32(22, w.uart.read(buf, sizeof buf));

  SettingsPatch p;
  p.mode = Mode::Heat;
  p.setpoint_c = 19.4f;
  p.fan = static_cast<Fan>(99);  // the remote cannot produce this
  w.unit.user_change(p);
  TEST_ASSERT_TRUE(w.unit.s.mode == Mode::Heat);
  TEST_ASSERT_EQUAL_FLOAT(19.0f, w.unit.s.setpoint_c);
  TEST_ASSERT_TRUE(w.unit.s.fan == Fan::Auto);
}

void run_fake_unit_tests() {
  RUN_TEST(test_fake_unit_connect_reply_is_r1);
  RUN_TEST(test_fake_unit_info_replies_match_the_golden_vectors);
  RUN_TEST(test_fake_unit_without_wide_vane_reads_zero);
  RUN_TEST(test_fake_unit_applies_flagged_fields_and_acks);
  RUN_TEST(test_fake_unit_wide_vane_needs_the_adjustment_bit);
  RUN_TEST(test_fake_unit_legacy_unit_misreads_an_extended_packet);
  RUN_TEST(test_fake_unit_remote_temperature_packets);
  RUN_TEST(test_fake_unit_stays_silent_on_bad_input);
  RUN_TEST(test_fake_unit_reply_faults);
  RUN_TEST(test_fake_unit_reply_timing_and_user_change);
}
