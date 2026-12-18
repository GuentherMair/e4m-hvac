#include <unity.h>

#include <cmath>
#include <vector>

#include "e4m/sensors/ports.hpp"
#include "e4m/sensors/sht40.hpp"
#include "e4m/product_events.hpp"
#include "sensors_fake_i2c.hpp"
#include "suites.hpp"

namespace {

using e4m::fakes::FakeI2c;
using namespace e4m::sensors;

constexpr uint8_t kAddr = 0x44;
constexpr uint64_t kT0 = 1000;

// Golden frame: T raw 0x6666 (25.0 C), RH raw 0x70A3, CRCs from the datasheet
// algorithm computed offline.
const std::vector<uint8_t> kFrame = {0x66, 0x66, 0x93, 0x70, 0xA3, 0x15};

void test_crc_datasheet_vectors() {
  const uint8_t beef[] = {0xBE, 0xEF};
  TEST_ASSERT_EQUAL_HEX8(0x92, sht40_crc8(beef, 2));
  const uint8_t zero[] = {0x00, 0x00};
  TEST_ASSERT_EQUAL_HEX8(0x81, sht40_crc8(zero, 2));
  const uint8_t ffff[] = {0xFF, 0xFF};
  TEST_ASSERT_EQUAL_HEX8(0xAC, sht40_crc8(ffff, 2));
  TEST_ASSERT_EQUAL_HEX8(0xFF, sht40_crc8(nullptr, 0));
  TEST_ASSERT_EQUAL_HEX8(0x93, sht40_crc8(kFrame.data(), 2));
  TEST_ASSERT_EQUAL_HEX8(0x15, sht40_crc8(kFrame.data() + 3, 2));
}

void test_conversion_endpoints_and_clamp() {
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -45.0f, sht40_temp_c(0));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 130.0f, sht40_temp_c(0xFFFF));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 25.0f, sht40_temp_c(0x6666));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, sht40_rh_pct(0));            // -6 clamped
  TEST_ASSERT_EQUAL_FLOAT(100.0f, sht40_rh_pct(0xFFFF));     // 119 clamped
  // -6 + 125 * raw / 65535 crosses 0 between raw 3145/3146 and 100 between
  // raw 55573/55574.
  TEST_ASSERT_EQUAL_FLOAT(0.0f, sht40_rh_pct(3145));
  TEST_ASSERT_TRUE(sht40_rh_pct(3146) > 0.0f);
  TEST_ASSERT_TRUE(sht40_rh_pct(55573) < 100.0f);
  TEST_ASSERT_EQUAL_FLOAT(100.0f, sht40_rh_pct(55574));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 49.0f, sht40_rh_pct(0x70A3));
}

struct Rig {
  FakeI2c bus;
  Sht40 sht{bus};
  Rig() {
    bus.attach(kAddr);
    bus.on_command(kAddr, 0xFD, kFrame);
  }
};

void test_start_sends_single_command_byte_without_reading() {
  Rig r;
  TEST_ASSERT_EQUAL(DrvStatus::Ok, r.sht.start(kT0));
  TEST_ASSERT_EQUAL_UINT32(1, r.bus.log().size());
  const auto& t = r.bus.log()[0];
  TEST_ASSERT_EQUAL(FakeI2c::Txn::Op::Write, t.op);
  TEST_ASSERT_EQUAL_UINT8(kAddr, t.addr);
  TEST_ASSERT_EQUAL_UINT32(1, t.out.size());
  TEST_ASSERT_EQUAL_HEX8(0xFD, t.out[0]);
  TEST_ASSERT_TRUE(r.sht.measuring());
  TEST_ASSERT_EQUAL_UINT64(kT0 + 10000, r.sht.ready_at_us());
}

void test_read_waits_for_ready_time_without_bus_traffic() {
  Rig r;
  r.sht.start(kT0);
  e4m::sensors::Sht40Sample s;
  TEST_ASSERT_EQUAL(DrvStatus::Pending, r.sht.read(kT0, s));
  TEST_ASSERT_EQUAL(DrvStatus::Pending, r.sht.read(kT0 + 9999, s));
  TEST_ASSERT_EQUAL_UINT32(1, r.bus.log().size());
  TEST_ASSERT_TRUE(r.sht.measuring());
}

void test_read_after_ready_returns_values_once() {
  Rig r;
  r.sht.start(kT0);
  Sht40Sample s;
  TEST_ASSERT_EQUAL(DrvStatus::Ok, r.sht.read(kT0 + 10000, s));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 25.0f, s.t_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 49.0f, s.rh_pct);
  TEST_ASSERT_FALSE(r.sht.measuring());
  TEST_ASSERT_EQUAL(DrvStatus::NotStarted, r.sht.read(kT0 + 20000, s));
}

void test_read_without_start_is_not_started() {
  Rig r;
  Sht40Sample s;
  TEST_ASSERT_EQUAL(DrvStatus::NotStarted, r.sht.read(kT0, s));
  TEST_ASSERT_EQUAL_UINT32(0, r.bus.log().size());
}

struct StartFault {
  I2cStatus bus;
  DrvStatus drv;
};

void test_start_failures_map_to_status() {
  const StartFault cases[] = {
      {I2cStatus::Nack, DrvStatus::Nack},
      {I2cStatus::Timeout, DrvStatus::Timeout},
      {I2cStatus::Error, DrvStatus::Bus},
  };
  for (const StartFault& c : cases) {
    Rig r;
    r.bus.fail_next(c.bus);
    TEST_ASSERT_EQUAL(c.drv, r.sht.start(kT0));
    TEST_ASSERT_FALSE(r.sht.measuring());
  }
}

void test_absent_chip_nacks_on_start() {
  FakeI2c bus;
  Sht40 sht(bus);
  TEST_ASSERT_EQUAL(DrvStatus::Nack, sht.start(kT0));
}

void test_read_transport_failures_end_the_measurement() {
  const StartFault cases[] = {
      {I2cStatus::Nack, DrvStatus::Nack},
      {I2cStatus::Timeout, DrvStatus::Timeout},
      {I2cStatus::Error, DrvStatus::Bus},
  };
  for (const StartFault& c : cases) {
    Rig r;
    r.sht.start(kT0);
    r.bus.fail_next(c.bus);
    Sht40Sample s;
    TEST_ASSERT_EQUAL(c.drv, r.sht.read(kT0 + 10000, s));
    TEST_ASSERT_FALSE(r.sht.measuring());
    TEST_ASSERT_TRUE(std::isnan(s.t_c));
    // The next cycle works again.
    TEST_ASSERT_EQUAL(DrvStatus::Ok, r.sht.start(kT0 + 5000000));
    TEST_ASSERT_EQUAL(DrvStatus::Ok, r.sht.read(kT0 + 5010000, s));
  }
}

void test_short_read_at_every_length() {
  for (size_t n = 0; n < 6; ++n) {
    Rig r;
    r.sht.start(kT0);
    r.bus.short_read_next(n);
    Sht40Sample s;
    TEST_ASSERT_EQUAL(DrvStatus::Short, r.sht.read(kT0 + 10000, s));
    TEST_ASSERT_TRUE(std::isnan(s.t_c));
    TEST_ASSERT_TRUE(std::isnan(s.rh_pct));
  }
}

void test_crc_error_at_every_byte_and_bit() {
  for (size_t byte = 0; byte < 6; ++byte) {
    for (int bit = 0; bit < 8; ++bit) {
      Rig r;
      r.sht.start(kT0);
      r.bus.corrupt_next_read(byte, static_cast<uint8_t>(1u << bit));
      Sht40Sample s;
      TEST_ASSERT_EQUAL(DrvStatus::Crc, r.sht.read(kT0 + 10000, s));
      TEST_ASSERT_TRUE(std::isnan(s.t_c));
      TEST_ASSERT_TRUE(std::isnan(s.rh_pct));
      TEST_ASSERT_FALSE(r.sht.measuring());
    }
  }
}

void test_garbage_frames_are_rejected() {
  const std::vector<std::vector<uint8_t>> frames = {
      {0, 0, 0, 0, 0, 0},
      {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
      {0x66, 0x66, 0x93, 0x00, 0x00, 0x00},  // good T word, bad RH word
      {0x00, 0x00, 0x00, 0x70, 0xA3, 0x15},  // bad T word, good RH word
  };
  for (const auto& f : frames) {
    Rig r;
    r.bus.set_command_frame(kAddr, 0xFD, f);
    r.sht.start(kT0);
    Sht40Sample s;
    TEST_ASSERT_EQUAL(DrvStatus::Crc, r.sht.read(kT0 + 10000, s));
  }
}

void test_extreme_raw_words_with_valid_crc_are_clamped_not_rejected() {
  Rig r;
  const uint8_t ff[] = {0xFF, 0xFF};
  const std::vector<uint8_t> frame = {0xFF, 0xFF, sht40_crc8(ff, 2),
                                      0xFF, 0xFF, sht40_crc8(ff, 2)};
  r.bus.set_command_frame(kAddr, 0xFD, frame);
  r.sht.start(kT0);
  Sht40Sample s;
  TEST_ASSERT_EQUAL(DrvStatus::Ok, r.sht.read(kT0 + 10000, s));
  TEST_ASSERT_EQUAL_FLOAT(100.0f, s.rh_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 130.0f, s.t_c);
}

void test_custom_address_is_used() {
  FakeI2c bus;
  bus.attach(0x45);
  bus.on_command(0x45, 0xFD, kFrame);
  Sht40 sht(bus, 0x45);
  TEST_ASSERT_EQUAL(DrvStatus::Ok, sht.start(kT0));
  TEST_ASSERT_EQUAL_UINT8(0x45, bus.log()[0].addr);
}

}  // namespace

void run_sht40_tests() {
  RUN_TEST(test_crc_datasheet_vectors);
  RUN_TEST(test_conversion_endpoints_and_clamp);
  RUN_TEST(test_start_sends_single_command_byte_without_reading);
  RUN_TEST(test_read_waits_for_ready_time_without_bus_traffic);
  RUN_TEST(test_read_after_ready_returns_values_once);
  RUN_TEST(test_read_without_start_is_not_started);
  RUN_TEST(test_start_failures_map_to_status);
  RUN_TEST(test_absent_chip_nacks_on_start);
  RUN_TEST(test_read_transport_failures_end_the_measurement);
  RUN_TEST(test_short_read_at_every_length);
  RUN_TEST(test_crc_error_at_every_byte_and_bit);
  RUN_TEST(test_garbage_frames_are_rejected);
  RUN_TEST(test_extreme_raw_words_with_valid_crc_are_clamped_not_rejected);
  RUN_TEST(test_custom_address_is_used);
}
