#include <unity.h>

#include "e4m/sensors/ports.hpp"
#include "e4m/product_events.hpp"
#include "sensors_fake_i2c.hpp"
#include "suites.hpp"

namespace {

using e4m::fakes::FakeI2c;
using e4m::sensors::I2cStatus;

void test_absent_address_nacks() {
  FakeI2c bus;
  uint8_t b = 0;
  TEST_ASSERT_EQUAL(I2cStatus::Nack, bus.write(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Nack, bus.read(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Nack, bus.write_read(0x44, &b, 1, &b, 1));
  bus.attach(0x44);
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x44, &b, 1));
  bus.detach(0x44);
  TEST_ASSERT_EQUAL(I2cStatus::Nack, bus.write(0x44, &b, 1));
}

void test_register_file_reads_and_auto_increment() {
  FakeI2c bus;
  bus.attach(0x76);
  const uint8_t data[] = {1, 2, 3, 4};
  bus.set_regs(0x76, 0x10, data, 4);
  const uint8_t reg = 0x11;
  uint8_t out[3] = {};
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write_read(0x76, &reg, 1, out, 3));
  TEST_ASSERT_EQUAL_UINT8(2, out[0]);
  TEST_ASSERT_EQUAL_UINT8(3, out[1]);
  TEST_ASSERT_EQUAL_UINT8(4, out[2]);
}

void test_register_writes_land_in_file_and_log() {
  FakeI2c bus;
  bus.attach(0x76);
  const uint8_t w[] = {0xF4, 0x57, 0x58};
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x76, w, 3));
  TEST_ASSERT_EQUAL_UINT8(0x57, bus.reg(0x76, 0xF4));
  TEST_ASSERT_EQUAL_UINT8(0x58, bus.reg(0x76, 0xF5));
  TEST_ASSERT_EQUAL_UINT32(1, bus.log().size());
  TEST_ASSERT_EQUAL_UINT32(3, bus.log()[0].out.size());
}

void test_command_responder_arms_one_read() {
  FakeI2c bus;
  bus.attach(0x44);
  bus.on_command(0x44, 0xFD, {1, 2, 3, 4, 5, 6});
  uint8_t out[6] = {};
  TEST_ASSERT_EQUAL(I2cStatus::Nack, bus.read(0x44, out, 6));
  const uint8_t cmd = 0xFD;
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x44, &cmd, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.read(0x44, out, 6));
  TEST_ASSERT_EQUAL_UINT8(6, out[5]);
  TEST_ASSERT_EQUAL(I2cStatus::Nack, bus.read(0x44, out, 6));
}

void test_fail_next_counts_down() {
  FakeI2c bus;
  bus.attach(0x44);
  uint8_t b = 0;
  bus.fail_next(I2cStatus::Timeout, 2);
  TEST_ASSERT_EQUAL(I2cStatus::Timeout, bus.write(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Timeout, bus.read(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x44, &b, 1));
}

void test_fail_at_hits_exactly_one_transaction() {
  FakeI2c bus;
  bus.attach(0x44);
  uint8_t b = 0;
  bus.fail_at(2, I2cStatus::Error);
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Error, bus.write(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x44, &b, 1));
}

void test_persistent_fault_per_address() {
  FakeI2c bus;
  bus.attach(0x44);
  bus.attach(0x76);
  uint8_t b = 0;
  bus.set_fault(0x44, I2cStatus::Error);
  TEST_ASSERT_EQUAL(I2cStatus::Error, bus.write(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Error, bus.write(0x44, &b, 1));
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x76, &b, 1));
  bus.set_fault(0x44, I2cStatus::Ok);
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write(0x44, &b, 1));
}

void test_short_read_delivers_prefix_only() {
  FakeI2c bus;
  bus.attach(0x76);
  const uint8_t data[] = {9, 8, 7, 6};
  bus.set_regs(0x76, 0, data, 4);
  const uint8_t reg = 0;
  uint8_t out[4] = {0xEE, 0xEE, 0xEE, 0xEE};
  bus.short_read_next(2);
  TEST_ASSERT_EQUAL(I2cStatus::Short, bus.write_read(0x76, &reg, 1, out, 4));
  TEST_ASSERT_EQUAL_UINT8(9, out[0]);
  TEST_ASSERT_EQUAL_UINT8(8, out[1]);
  TEST_ASSERT_EQUAL_UINT8(0xEE, out[2]);
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write_read(0x76, &reg, 1, out, 4));
}

void test_corrupt_next_read_flips_one_byte_once() {
  FakeI2c bus;
  bus.attach(0x76);
  const uint8_t data[] = {1, 2, 3};
  bus.set_regs(0x76, 0, data, 3);
  const uint8_t reg = 0;
  uint8_t out[3] = {};
  bus.corrupt_next_read(1, 0x80);
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write_read(0x76, &reg, 1, out, 3));
  TEST_ASSERT_EQUAL_UINT8(0x82, out[1]);
  TEST_ASSERT_EQUAL(I2cStatus::Ok, bus.write_read(0x76, &reg, 1, out, 3));
  TEST_ASSERT_EQUAL_UINT8(2, out[1]);
}

}  // namespace

void run_fake_i2c_tests() {
  RUN_TEST(test_absent_address_nacks);
  RUN_TEST(test_register_file_reads_and_auto_increment);
  RUN_TEST(test_register_writes_land_in_file_and_log);
  RUN_TEST(test_command_responder_arms_one_read);
  RUN_TEST(test_fail_next_counts_down);
  RUN_TEST(test_fail_at_hits_exactly_one_transaction);
  RUN_TEST(test_persistent_fault_per_address);
  RUN_TEST(test_short_read_delivers_prefix_only);
  RUN_TEST(test_corrupt_next_read_flips_one_byte_once);
}
