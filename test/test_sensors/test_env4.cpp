#include <unity.h>

#include <cmath>
#include <vector>

#include "e4m/sensors/bmp280.hpp"
#include "e4m/sensors/env4.hpp"
#include "e4m/sensors/ports.hpp"
#include "e4m/sensors/sht40.hpp"
#include "e4m/product_events.hpp"
#include "sensors_fake_env4_chips.hpp"
#include "sensors_fake_i2c.hpp"
#include "suites.hpp"

namespace {

using e4m::EnvReading;
using e4m::fakes::FakeI2c;
using namespace e4m::sensors;

constexpr uint64_t kT0 = 1000000;
constexpr uint64_t kPeriod = 5000000;
constexpr uint8_t kShtAddr = 0x44;
constexpr uint8_t kBmpAddr = 0x76;

struct Rig {
  FakeI2c bus;
  Env4Sensor env{bus};
  explicit Rig(bool sht = true, bool bmp = true) {
    if (sht) e4m::fakes::attach_sht40(bus);
    if (bmp) attach_bmp();
  }
  void attach_bmp() { e4m::fakes::attach_bmp280(bus); }
  size_t traffic(uint8_t addr) const {
    size_t n = 0;
    for (const auto& t : bus.log()) n += t.addr == addr ? 1 : 0;
    return n;
  }
};

// Runs poll() at the due time until it yields a reading or reports failure.
std::optional<EnvReading> next_result(Env4Sensor& e, uint64_t& now) {
  for (int i = 0; i < 3; ++i) {
    now = std::max(now, e.next_due_us());
    auto r = e.poll(now);
    if (r || e.last_poll_failed()) return r;
  }
  return std::nullopt;
}

void expect_nan(float v) { TEST_ASSERT_TRUE(std::isnan(v)); }

void test_full_unit_first_reading() {
  Rig r;
  TEST_ASSERT_EQUAL(e4m::SensorKind::Env4, r.env.kind());
  TEST_ASSERT_TRUE(r.env.begin(kT0));
  TEST_ASSERT_TRUE(r.env.sht_present());
  TEST_ASSERT_TRUE(r.env.bmp_present());
  // The BMP280 needs 50 ms for its first conversion, the SHT40 only 10 ms.
  TEST_ASSERT_EQUAL_UINT64(kT0 + 50000, r.env.next_due_us());
  TEST_ASSERT_FALSE(r.env.poll(kT0 + 49999).has_value());
  TEST_ASSERT_FALSE(r.env.last_poll_failed());
  const auto rd = r.env.poll(kT0 + 50000);
  TEST_ASSERT_TRUE(rd.has_value());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 25.0f, rd->t_c);  // SHT40 temperature
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 49.0f, rd->rh_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 100653.27f, rd->p_pa);
  TEST_ASSERT_EQUAL_UINT64(kT0 + 50000, rd->at_us);
  expect_nan(rd->gas_ohm);
  expect_nan(rd->iaq);
  expect_nan(rd->static_iaq);
  expect_nan(rd->co2eq_ppm);
  expect_nan(rd->bvoc_ppm);
  expect_nan(rd->gas_pct);
  expect_nan(rd->dew_point_c);
  expect_nan(rd->abs_humidity_gm3);
  TEST_ASSERT_EQUAL_UINT8(0xFF, rd->iaq_accuracy);
  TEST_ASSERT_FALSE(rd->valid_climate);
  TEST_ASSERT_FALSE(rd->valid_iaq);
}

void test_cycles_are_anchored_and_do_not_drift() {
  Rig r;
  r.env.begin(kT0);
  uint64_t now = kT0 + 50000;
  TEST_ASSERT_TRUE(r.env.poll(now).has_value());
  TEST_ASSERT_EQUAL_UINT64(kT0 + kPeriod, r.env.next_due_us());
  // Cycle 2 starts 3 ms late, reads 10 ms after the actual start.
  now = kT0 + kPeriod + 3000;
  TEST_ASSERT_FALSE(r.env.poll(now).has_value());
  TEST_ASSERT_FALSE(r.env.last_poll_failed());
  TEST_ASSERT_EQUAL_UINT64(now + 10000, r.env.next_due_us());
  now += 10000;
  TEST_ASSERT_TRUE(r.env.poll(now).has_value());
  TEST_ASSERT_EQUAL_UINT64(kT0 + 2 * kPeriod, r.env.next_due_us());
}

void test_stall_longer_than_a_period_reanchors_without_burst() {
  Rig r;
  r.env.begin(kT0);
  r.env.poll(kT0 + 50000);
  uint64_t now = kT0 + 4 * kPeriod + 777;
  TEST_ASSERT_FALSE(r.env.poll(now).has_value());
  now += 10000;
  TEST_ASSERT_TRUE(r.env.poll(now).has_value());
  TEST_ASSERT_EQUAL_UINT64(now + kPeriod, r.env.next_due_us());
}

void test_one_bus_pass_per_cycle() {
  Rig r;
  r.env.begin(kT0);
  uint64_t now = kT0;
  next_result(r.env, now);
  r.bus.clear_log();
  next_result(r.env, now);
  // Cycle: SHT40 command + SHT40 read + one BMP280 burst read.
  TEST_ASSERT_EQUAL_UINT32(3, r.bus.log().size());
}

void test_bmp_only_when_sht_absent() {
  Rig r(false, true);
  TEST_ASSERT_TRUE(r.env.begin(kT0));
  TEST_ASSERT_FALSE(r.env.sht_present());
  uint64_t now = kT0;
  const auto rd = next_result(r.env, now);
  TEST_ASSERT_TRUE(rd.has_value());
  TEST_ASSERT_FLOAT_WITHIN(0.005f, 25.08f, rd->t_c);  // BMP280 temperature
  expect_nan(rd->rh_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 100653.27f, rd->p_pa);
}

void test_sht_only_when_bmp_absent() {
  Rig r(true, false);
  TEST_ASSERT_TRUE(r.env.begin(kT0));
  TEST_ASSERT_FALSE(r.env.bmp_present());
  TEST_ASSERT_EQUAL_UINT64(kT0 + 10000, r.env.next_due_us());
  uint64_t now = kT0;
  const auto rd = next_result(r.env, now);
  TEST_ASSERT_TRUE(rd.has_value());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 25.0f, rd->t_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 49.0f, rd->rh_pct);
  expect_nan(rd->p_pa);
}

void test_nothing_answers() {
  Rig r(false, false);
  TEST_ASSERT_FALSE(r.env.begin(kT0));
  TEST_ASSERT_FALSE(r.env.sht_present());
  TEST_ASSERT_FALSE(r.env.bmp_present());
}

void test_foreign_chip_at_bmp_address_is_not_taken() {
  // An ENV Pro (BME688, id 0x61) at 0x76 must not be read as a BMP280.
  Rig r(true, true);
  r.bus.set_reg(kBmpAddr, 0xD0, 0x61);
  TEST_ASSERT_TRUE(r.env.begin(kT0));
  TEST_ASSERT_FALSE(r.env.bmp_present());
  TEST_ASSERT_TRUE(r.env.sht_present());
}

void test_sht_read_error_is_partial_not_failed() {
  Rig r;
  r.env.begin(kT0);
  // First read after begin is the SHT40 frame: corrupt it.
  r.bus.corrupt_next_read(0, 0x40);
  const auto rd = r.env.poll(kT0 + 50000);
  TEST_ASSERT_TRUE(rd.has_value());
  TEST_ASSERT_FALSE(r.env.last_poll_failed());
  TEST_ASSERT_FLOAT_WITHIN(0.005f, 25.08f, rd->t_c);
  expect_nan(rd->rh_pct);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 100653.27f, rd->p_pa);
  TEST_ASSERT_TRUE(r.env.sht_present());
}

void test_half_is_dropped_after_consecutive_failures_and_reprobed() {
  Rig r;
  r.env.begin(kT0);
  uint64_t now = kT0;
  TEST_ASSERT_TRUE(next_result(r.env, now).has_value());
  r.bus.set_fault(kShtAddr, I2cStatus::Nack);
  for (int i = 0; i < 2; ++i) {
    const auto rd = next_result(r.env, now);
    TEST_ASSERT_TRUE(rd.has_value());
    expect_nan(rd->rh_pct);
    TEST_ASSERT_TRUE(r.env.sht_present());
  }
  const auto third = next_result(r.env, now);
  TEST_ASSERT_TRUE(third.has_value());
  TEST_ASSERT_FALSE(r.env.sht_present());
  const uint64_t dropped_at = now;

  // While dropped the chip is left alone until the reprobe interval.
  const size_t before = r.traffic(kShtAddr);
  while (now + kPeriod < dropped_at + 60000000) {
    TEST_ASSERT_TRUE(next_result(r.env, now).has_value());
  }
  TEST_ASSERT_EQUAL_UINT32(before, r.traffic(kShtAddr));

  // Still NACKing at the first reprobe: stays dropped, one attempt only.
  while (r.traffic(kShtAddr) == before) next_result(r.env, now);
  TEST_ASSERT_FALSE(r.env.sht_present());
  r.bus.set_fault(kShtAddr, I2cStatus::Ok);

  // Next reprobe finds it again and RH comes back.
  const uint64_t cleared_at = now;
  std::optional<EnvReading> rd;
  while (now < cleared_at + 200000000) {
    rd = next_result(r.env, now);
    if (rd && !std::isnan(rd->rh_pct)) break;
  }
  TEST_ASSERT_TRUE(rd.has_value());
  TEST_ASSERT_TRUE(r.env.sht_present());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 49.0f, rd->rh_pct);
  TEST_ASSERT_TRUE(now - cleared_at <= 60000000 + kPeriod);
}

void test_isolated_glitches_do_not_drop_a_half() {
  Rig r;
  r.env.begin(kT0);
  uint64_t now = kT0;
  next_result(r.env, now);
  for (int i = 0; i < 20; ++i) {
    // One bad cycle, then good ones: never reaches three in a row.
    r.bus.set_fault(kShtAddr, I2cStatus::Timeout);
    next_result(r.env, now);
    next_result(r.env, now);
    r.bus.set_fault(kShtAddr, I2cStatus::Ok);
    const auto rd = next_result(r.env, now);
    TEST_ASSERT_TRUE(rd.has_value());
    TEST_ASSERT_TRUE(r.env.sht_present());
  }
}

void test_total_loss_reports_failure_every_cycle() {
  Rig r;
  r.env.begin(kT0);
  uint64_t now = kT0;
  r.bus.set_fault(kShtAddr, I2cStatus::Nack);
  r.bus.set_fault(kBmpAddr, I2cStatus::Nack);
  for (int i = 0; i < 6; ++i) {
    const auto rd = next_result(r.env, now);
    TEST_ASSERT_FALSE(rd.has_value());
    TEST_ASSERT_TRUE(r.env.last_poll_failed());
  }
}

void test_begin_again_after_loss_recovers() {
  Rig r;
  r.env.begin(kT0);
  uint64_t now = kT0;
  r.bus.set_fault(kShtAddr, I2cStatus::Nack);
  r.bus.set_fault(kBmpAddr, I2cStatus::Nack);
  for (int i = 0; i < 4; ++i) next_result(r.env, now);
  TEST_ASSERT_FALSE(r.env.begin(now));
  r.bus.set_fault(kShtAddr, I2cStatus::Ok);
  r.bus.set_fault(kBmpAddr, I2cStatus::Ok);
  now += 60000000;
  TEST_ASSERT_TRUE(r.env.begin(now));
  const auto rd = next_result(r.env, now);
  TEST_ASSERT_TRUE(rd.has_value());
  TEST_ASSERT_FALSE(std::isnan(rd->rh_pct));
  TEST_ASSERT_FALSE(std::isnan(rd->p_pa));
}

void test_bmp_hot_plug_joins_at_the_next_reprobe() {
  Rig r(true, true);
  r.bus.detach(kBmpAddr);
  r.env.begin(kT0);
  TEST_ASSERT_FALSE(r.env.bmp_present());
  r.attach_bmp();
  uint64_t now = kT0;
  std::optional<EnvReading> rd;
  while (now < kT0 + 200000000) {
    rd = next_result(r.env, now);
    TEST_ASSERT_TRUE(rd.has_value());
    if (!std::isnan(rd->p_pa)) break;
  }
  TEST_ASSERT_TRUE(r.env.bmp_present());
  TEST_ASSERT_FALSE(std::isnan(rd->p_pa));
}

}  // namespace

void run_env4_tests() {
  RUN_TEST(test_full_unit_first_reading);
  RUN_TEST(test_cycles_are_anchored_and_do_not_drift);
  RUN_TEST(test_stall_longer_than_a_period_reanchors_without_burst);
  RUN_TEST(test_one_bus_pass_per_cycle);
  RUN_TEST(test_bmp_only_when_sht_absent);
  RUN_TEST(test_sht_only_when_bmp_absent);
  RUN_TEST(test_nothing_answers);
  RUN_TEST(test_foreign_chip_at_bmp_address_is_not_taken);
  RUN_TEST(test_sht_read_error_is_partial_not_failed);
  RUN_TEST(test_half_is_dropped_after_consecutive_failures_and_reprobed);
  RUN_TEST(test_isolated_glitches_do_not_drop_a_half);
  RUN_TEST(test_total_loss_reports_failure_every_cycle);
  RUN_TEST(test_begin_again_after_loss_recovers);
  RUN_TEST(test_bmp_hot_plug_joins_at_the_next_reprobe);
}
