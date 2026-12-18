#include <unity.h>

#include <climits>
#include <cmath>
#include <cstring>
#include <vector>

#include "e4m/sensors/bmp280.hpp"
#include "e4m/sensors/ports.hpp"
#include "e4m/product_events.hpp"
#include "sensors_fake_i2c.hpp"
#include "suites.hpp"

namespace {

using e4m::fakes::FakeI2c;
using namespace e4m::sensors;

// Bosch BMP280 datasheet, section 3.11.3 worked example.
Bmp280Calib datasheet_calib() {
  Bmp280Calib c;
  c.t1 = 27504;
  c.t2 = 26435;
  c.t3 = -1000;
  c.p1 = 36477;
  c.p2 = -10685;
  c.p3 = 3024;
  c.p4 = 2855;
  c.p5 = 140;
  c.p6 = -7;
  c.p7 = 15500;
  c.p8 = -14600;
  c.p9 = 6000;
  return c;
}
constexpr int32_t kAdcT = 519888;
constexpr int32_t kAdcP = 415148;

void put16(uint8_t* b, int idx, uint16_t v) {
  b[idx * 2] = static_cast<uint8_t>(v & 0xFF);
  b[idx * 2 + 1] = static_cast<uint8_t>(v >> 8);
}

void calib_bytes(const Bmp280Calib& c, uint8_t* b) {
  put16(b, 0, c.t1);
  put16(b, 1, static_cast<uint16_t>(c.t2));
  put16(b, 2, static_cast<uint16_t>(c.t3));
  put16(b, 3, c.p1);
  put16(b, 4, static_cast<uint16_t>(c.p2));
  put16(b, 5, static_cast<uint16_t>(c.p3));
  put16(b, 6, static_cast<uint16_t>(c.p4));
  put16(b, 7, static_cast<uint16_t>(c.p5));
  put16(b, 8, static_cast<uint16_t>(c.p6));
  put16(b, 9, static_cast<uint16_t>(c.p7));
  put16(b, 10, static_cast<uint16_t>(c.p8));
  put16(b, 11, static_cast<uint16_t>(c.p9));
}

// Registers 0xF7..0xFC: press msb/lsb/xlsb, temp msb/lsb/xlsb.
void raw_bytes(int32_t adc_p, int32_t adc_t, uint8_t* b) {
  b[0] = static_cast<uint8_t>(adc_p >> 12);
  b[1] = static_cast<uint8_t>(adc_p >> 4);
  b[2] = static_cast<uint8_t>((adc_p & 0xF) << 4);
  b[3] = static_cast<uint8_t>(adc_t >> 12);
  b[4] = static_cast<uint8_t>(adc_t >> 4);
  b[5] = static_cast<uint8_t>((adc_t & 0xF) << 4);
}

struct Lcg {
  uint32_t s;
  uint32_t next() {
    s = s * 1664525u + 1013904223u;
    return s;
  }
};

void test_parse_calib_datasheet_roundtrip() {
  uint8_t b[24];
  calib_bytes(datasheet_calib(), b);
  // Spot check the first words as they appear on the wire.
  TEST_ASSERT_EQUAL_HEX8(0x70, b[0]);
  TEST_ASSERT_EQUAL_HEX8(0x6B, b[1]);
  Bmp280Calib c;
  TEST_ASSERT_TRUE(bmp280_parse_calib(b, c));
  const Bmp280Calib d = datasheet_calib();
  TEST_ASSERT_EQUAL_UINT16(d.t1, c.t1);
  TEST_ASSERT_EQUAL_INT16(d.t2, c.t2);
  TEST_ASSERT_EQUAL_INT16(d.t3, c.t3);
  TEST_ASSERT_EQUAL_UINT16(d.p1, c.p1);
  TEST_ASSERT_EQUAL_INT16(d.p2, c.p2);
  TEST_ASSERT_EQUAL_INT16(d.p3, c.p3);
  TEST_ASSERT_EQUAL_INT16(d.p4, c.p4);
  TEST_ASSERT_EQUAL_INT16(d.p5, c.p5);
  TEST_ASSERT_EQUAL_INT16(d.p6, c.p6);
  TEST_ASSERT_EQUAL_INT16(d.p7, c.p7);
  TEST_ASSERT_EQUAL_INT16(d.p8, c.p8);
  TEST_ASSERT_EQUAL_INT16(d.p9, c.p9);
}

void test_parse_calib_rejects_bus_garbage() {
  uint8_t b[24];
  Bmp280Calib c;
  std::memset(b, 0x00, sizeof b);
  TEST_ASSERT_FALSE(bmp280_parse_calib(b, c));
  std::memset(b, 0xFF, sizeof b);
  TEST_ASSERT_FALSE(bmp280_parse_calib(b, c));
  calib_bytes(datasheet_calib(), b);
  b[0] = 0;
  b[1] = 0;  // T1 = 0
  TEST_ASSERT_FALSE(bmp280_parse_calib(b, c));
  calib_bytes(datasheet_calib(), b);
  b[6] = 0;
  b[7] = 0;  // P1 = 0
  TEST_ASSERT_FALSE(bmp280_parse_calib(b, c));
}

void test_datasheet_temperature_vector() {
  int32_t t_fine = 0;
  const int32_t t = bmp280_comp_temp(datasheet_calib(), kAdcT, t_fine);
  TEST_ASSERT_EQUAL_INT32(2508, t);
  TEST_ASSERT_EQUAL_INT32(128422, t_fine);
}

void test_datasheet_pressure_vectors() {
  const Bmp280Calib c = datasheet_calib();
  int32_t t_fine = 0;
  bmp280_comp_temp(c, kAdcT, t_fine);
  uint32_t p32 = 0;
  TEST_ASSERT_TRUE(bmp280_comp_press32(c, kAdcP, t_fine, p32));
  TEST_ASSERT_EQUAL_UINT32(100656, p32);
  // The 32-bit variant is the coarse one: within 3 Pa of the datasheet value.
  TEST_ASSERT_FLOAT_WITHIN(3.0f, 100653.27f, static_cast<float>(p32));
  uint32_t p64 = 0;
  TEST_ASSERT_TRUE(bmp280_comp_press64(c, kAdcP, t_fine, p64));
  TEST_ASSERT_EQUAL_UINT32(25767233, p64);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 100653.27f, static_cast<float>(p64) / 256.0f);
}

struct RefPoint {
  int32_t adc_t, adc_p;
  int32_t temp;
  uint32_t p32, p64;
};

// Independent transcription of the datasheet algorithms (Python bigints).
void test_reference_points() {
  const RefPoint pts[] = {
      {500000, 400000, 1885, 102287, 26184692},
      {500000, 350000, 1885, 110850, 28376756},
      {500000, 450000, 1885, 93749, 23999064},
      {560000, 415148, 3763, 102593, 26263379},
      {450000, 415148, 313, 97298, 24907679},
      {519888, 300000, 2508, 120601, 30873084},
      {519888, 500000, 2508, 86045, 22027034},
      {0, 415148, -14088, 77126, 19744336},
      {1048575, 415148, 18755, 125166, 32041603},
  };
  const Bmp280Calib c = datasheet_calib();
  for (const RefPoint& p : pts) {
    int32_t tf = 0;
    uint32_t p32 = 0, p64 = 0;
    TEST_ASSERT_EQUAL_INT32(p.temp, bmp280_comp_temp(c, p.adc_t, tf));
    TEST_ASSERT_TRUE(bmp280_comp_press32(c, p.adc_p, tf, p32));
    TEST_ASSERT_TRUE(bmp280_comp_press64(c, p.adc_p, tf, p64));
    TEST_ASSERT_EQUAL_UINT32(p.p32, p32);
    TEST_ASSERT_EQUAL_UINT32(p.p64, p64);
  }
}

void test_both_pressure_variants_agree_within_a_few_pa() {
  const Bmp280Calib c = datasheet_calib();
  int32_t tf = 0;
  bmp280_comp_temp(c, kAdcT, tf);
  for (int32_t adc_p = 300000; adc_p <= 500000; adc_p += 997) {
    uint32_t p32 = 0, p64 = 0;
    TEST_ASSERT_TRUE(bmp280_comp_press32(c, adc_p, tf, p32));
    TEST_ASSERT_TRUE(bmp280_comp_press64(c, adc_p, tf, p64));
    const float d = static_cast<float>(p32) - static_cast<float>(p64) / 256.0f;
    TEST_ASSERT_TRUE(std::fabs(d) < 5.0f);
  }
}

void test_temperature_monotonic_in_raw() {
  const Bmp280Calib c = datasheet_calib();
  int32_t tf = 0;
  int32_t prev = bmp280_comp_temp(c, 0, tf);
  for (int32_t adc = 997; adc <= 0xFFFFF; adc += 997) {
    const int32_t t = bmp280_comp_temp(c, adc, tf);
    TEST_ASSERT_TRUE(t >= prev);
    prev = t;
  }
}

void test_pressure_monotonic_decreasing_in_raw() {
  const Bmp280Calib c = datasheet_calib();
  int32_t tf = 0;
  bmp280_comp_temp(c, kAdcT, tf);
  uint32_t prev32 = UINT32_MAX, prev64 = UINT32_MAX;
  for (int32_t adc = 300000; adc <= 500000; adc += 101) {
    uint32_t p32 = 0, p64 = 0;
    TEST_ASSERT_TRUE(bmp280_comp_press32(c, adc, tf, p32));
    TEST_ASSERT_TRUE(bmp280_comp_press64(c, adc, tf, p64));
    TEST_ASSERT_TRUE(p32 <= prev32);
    TEST_ASSERT_TRUE(p64 <= prev64);
    prev32 = p32;
    prev64 = p64;
  }
}

Bmp280Calib extreme_calib(int variant) {
  Bmp280Calib c;
  switch (variant) {
    case 0:
      c.t1 = 65535; c.t2 = 32767; c.t3 = 32767; c.p1 = 65535;
      c.p2 = 32767; c.p3 = 32767; c.p4 = 32767; c.p5 = 32767;
      c.p6 = 32767; c.p7 = 32767; c.p8 = 32767; c.p9 = 32767;
      break;
    case 1:
      c.t1 = 1; c.t2 = INT16_MIN; c.t3 = INT16_MIN; c.p1 = 1;
      c.p2 = INT16_MIN; c.p3 = INT16_MIN; c.p4 = INT16_MIN;
      c.p5 = INT16_MIN; c.p6 = INT16_MIN; c.p7 = INT16_MIN;
      c.p8 = INT16_MIN; c.p9 = INT16_MIN;
      break;
    case 2:
      c.t1 = 65535; c.t2 = INT16_MIN; c.t3 = 32767; c.p1 = 1;
      c.p2 = 32767; c.p3 = INT16_MIN; c.p4 = 32767; c.p5 = INT16_MIN;
      c.p6 = 32767; c.p7 = INT16_MIN; c.p8 = 32767; c.p9 = INT16_MIN;
      break;
    default:
      c = datasheet_calib();
  }
  return c;
}

// Run under ASan+UBSan with no recovery: any signed overflow or bad shift
// aborts the suite.
void test_extremes_do_not_overflow() {
  const int32_t raws[] = {INT32_MIN, -1, 0, 1, 0x7FFFF, 0x80000, 0xFFFFF,
                          0x100000, INT32_MAX};
  const int32_t t_fines[] = {INT32_MIN, -5000000, -1, 0, 1, 128422, 5000000,
                             INT32_MAX};
  for (int v = 0; v < 4; ++v) {
    const Bmp280Calib c = extreme_calib(v);
    for (int32_t adc_t : raws) {
      int32_t tf = 0;
      const int32_t t = bmp280_comp_temp(c, adc_t, tf);
      // 20-bit input bounds the result: roughly +-2^23 for t_fine.
      TEST_ASSERT_TRUE(tf > -(1 << 23) && tf < (1 << 23));
      TEST_ASSERT_TRUE(t > -(1 << 20) && t < (1 << 20));
    }
    for (int32_t adc_p : raws) {
      for (int32_t tf : t_fines) {
        uint32_t p32 = 0, p64 = 0;
        const bool ok32 = bmp280_comp_press32(c, adc_p, tf, p32);
        const bool ok64 = bmp280_comp_press64(c, adc_p, tf, p64);
        (void)ok32;
        (void)ok64;
      }
    }
  }
}

void test_random_calibrations_never_overflow_and_zero_p1_is_rejected() {
  Lcg rng{12345};
  int rejected = 0;
  for (int i = 0; i < 4000; ++i) {
    Bmp280Calib c;
    c.t1 = static_cast<uint16_t>(rng.next() >> 8);
    c.t2 = static_cast<int16_t>(rng.next() >> 8);
    c.t3 = static_cast<int16_t>(rng.next() >> 8);
    c.p1 = static_cast<uint16_t>(rng.next() >> 8);
    c.p2 = static_cast<int16_t>(rng.next() >> 8);
    c.p3 = static_cast<int16_t>(rng.next() >> 8);
    c.p4 = static_cast<int16_t>(rng.next() >> 8);
    c.p5 = static_cast<int16_t>(rng.next() >> 8);
    c.p6 = static_cast<int16_t>(rng.next() >> 8);
    c.p7 = static_cast<int16_t>(rng.next() >> 8);
    c.p8 = static_cast<int16_t>(rng.next() >> 8);
    c.p9 = static_cast<int16_t>(rng.next() >> 8);
    const int32_t adc_t = static_cast<int32_t>(rng.next() & 0xFFFFF);
    const int32_t adc_p = static_cast<int32_t>(rng.next() & 0xFFFFF);
    int32_t tf = 0;
    bmp280_comp_temp(c, adc_t, tf);
    uint32_t p32 = 0, p64 = 0;
    if (!bmp280_comp_press32(c, adc_p, tf, p32)) ++rejected;
    if (!bmp280_comp_press64(c, adc_p, tf, p64)) ++rejected;
  }
  TEST_ASSERT_TRUE(rejected > 0);
}

// ---- driver over the fake bus ---------------------------------------------

constexpr uint8_t kAddr = 0x76;
constexpr uint64_t kT0 = 5000;

struct Rig {
  FakeI2c bus;
  Bmp280 bmp{bus};
  Rig(uint8_t chip_id = 0x58, const Bmp280Calib& c = datasheet_calib()) {
    bus.attach(kAddr);
    bus.set_reg(kAddr, 0xD0, chip_id);
    uint8_t cal[24];
    calib_bytes(c, cal);
    bus.set_regs(kAddr, 0x88, cal, 24);
    set_raw(kAdcP, kAdcT);
  }
  void set_raw(int32_t adc_p, int32_t adc_t) {
    uint8_t raw[6];
    raw_bytes(adc_p, adc_t, raw);
    bus.set_regs(kAddr, 0xF7, raw, 6);
  }
};

void test_begin_configures_chip_in_safe_order() {
  Rig r;
  TEST_ASSERT_EQUAL(DrvStatus::Ok, r.bmp.begin(kT0));
  TEST_ASSERT_TRUE(r.bmp.configured());
  TEST_ASSERT_EQUAL_UINT64(kT0 + 50000, r.bmp.ready_at_us());
  // Registers end as: ctrl_meas T x2, P x16, normal; config 500 ms, IIR x16.
  TEST_ASSERT_EQUAL_HEX8(0x57, r.bus.reg(kAddr, 0xF4));
  TEST_ASSERT_EQUAL_HEX8(0x90, r.bus.reg(kAddr, 0xF5));
  // Config is written while sleeping: sleep ctrl_meas, config, normal.
  const auto& log = r.bus.log();
  TEST_ASSERT_EQUAL_UINT32(5, log.size());
  TEST_ASSERT_EQUAL_HEX8(0xD0, log[0].out[0]);
  TEST_ASSERT_EQUAL_HEX8(0x88, log[1].out[0]);
  TEST_ASSERT_EQUAL_UINT32(24, log[1].read_len);
  const uint8_t w0[] = {0xF4, 0x54}, w1[] = {0xF5, 0x90}, w2[] = {0xF4, 0x57};
  const uint8_t* want[] = {w0, w1, w2};
  for (int i = 0; i < 3; ++i) {
    const auto& t = log[2 + i];
    TEST_ASSERT_EQUAL(FakeI2c::Txn::Op::Write, t.op);
    TEST_ASSERT_EQUAL_UINT32(2, t.out.size());
    TEST_ASSERT_EQUAL_HEX8(want[i][0], t.out[0]);
    TEST_ASSERT_EQUAL_HEX8(want[i][1], t.out[1]);
  }
}

void test_begin_accepts_bmp280_chip_ids_only() {
  const uint8_t ok_ids[] = {0x56, 0x57, 0x58};
  for (uint8_t id : ok_ids) {
    Rig r(id);
    TEST_ASSERT_EQUAL(DrvStatus::Ok, r.bmp.begin(kT0));
  }
  // 0x60 = BME280, 0x61 = BME680/688, 0x00/0xFF = nothing sensible.
  const uint8_t bad_ids[] = {0x60, 0x61, 0x00, 0xFF, 0x59, 0x55};
  for (uint8_t id : bad_ids) {
    Rig r(id);
    TEST_ASSERT_EQUAL(DrvStatus::BadId, r.bmp.begin(kT0));
    TEST_ASSERT_FALSE(r.bmp.configured());
    // Nothing was written to a chip we do not recognise.
    TEST_ASSERT_EQUAL_HEX8(0x00, r.bus.reg(kAddr, 0xF4));
  }
}

void test_begin_absent_chip() {
  FakeI2c bus;
  Bmp280 bmp(bus);
  TEST_ASSERT_EQUAL(DrvStatus::Nack, bmp.begin(kT0));
  TEST_ASSERT_FALSE(bmp.configured());
}

void test_begin_bad_calibration() {
  Rig r;
  uint8_t ff[24];
  std::memset(ff, 0xFF, sizeof ff);
  r.bus.set_regs(kAddr, 0x88, ff, 24);
  TEST_ASSERT_EQUAL(DrvStatus::BadCalib, r.bmp.begin(kT0));
  TEST_ASSERT_FALSE(r.bmp.configured());
}

void test_begin_failure_at_every_transaction() {
  const I2cStatus faults[] = {I2cStatus::Nack, I2cStatus::Timeout,
                              I2cStatus::Error, I2cStatus::Short};
  for (size_t step = 0; step < 5; ++step) {
    for (I2cStatus f : faults) {
      Rig r;
      r.bus.fail_at(step, f);
      const DrvStatus st = r.bmp.begin(kT0);
      TEST_ASSERT_TRUE(st != DrvStatus::Ok);
      TEST_ASSERT_FALSE(r.bmp.configured());
      // A retry on a healthy bus succeeds.
      TEST_ASSERT_EQUAL(DrvStatus::Ok, r.bmp.begin(kT0 + 60000000));
    }
  }
}

void test_read_waits_for_first_conversion() {
  Rig r;
  r.bmp.begin(kT0);
  const size_t n = r.bus.log().size();
  Bmp280Sample s;
  TEST_ASSERT_EQUAL(DrvStatus::Pending, r.bmp.read(kT0 + 49999, s));
  TEST_ASSERT_EQUAL_UINT32(n, r.bus.log().size());
  TEST_ASSERT_EQUAL(DrvStatus::Ok, r.bmp.read(kT0 + 50000, s));
  TEST_ASSERT_EQUAL_UINT32(n + 1, r.bus.log().size());
}

void test_read_returns_datasheet_example() {
  Rig r;
  r.bmp.begin(kT0);
  Bmp280Sample s;
  TEST_ASSERT_EQUAL(DrvStatus::Ok, r.bmp.read(kT0 + 50000, s));
  TEST_ASSERT_FLOAT_WITHIN(0.005f, 25.08f, s.t_c);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 100653.27f, s.p_pa);
  // One burst read of the six data registers starting at 0xF7.
  const auto& t = r.bus.log().back();
  TEST_ASSERT_EQUAL(FakeI2c::Txn::Op::WriteRead, t.op);
  TEST_ASSERT_EQUAL_HEX8(0xF7, t.out[0]);
  TEST_ASSERT_EQUAL_UINT32(6, t.read_len);
}

void test_read_before_begin_is_not_started() {
  Rig r;
  Bmp280Sample s;
  TEST_ASSERT_EQUAL(DrvStatus::NotStarted, r.bmp.read(kT0, s));
  TEST_ASSERT_EQUAL_UINT32(0, r.bus.log().size());
}

void test_read_skipped_or_unready_output_is_no_data() {
  // 0x80000 is what the chip reports before the first conversion finishes
  // (or when a channel is skipped).
  const int32_t cases[][2] = {{0x80000, kAdcT}, {kAdcP, 0x80000},
                              {0x80000, 0x80000}};
  for (const auto& c : cases) {
    Rig r;
    r.bmp.begin(kT0);
    r.set_raw(c[0], c[1]);
    Bmp280Sample s;
    TEST_ASSERT_EQUAL(DrvStatus::NoData, r.bmp.read(kT0 + 50000, s));
    TEST_ASSERT_TRUE(std::isnan(s.t_c));
    TEST_ASSERT_TRUE(std::isnan(s.p_pa));
  }
}

void test_read_failures_map_to_status() {
  struct C { I2cStatus bus; DrvStatus drv; };
  const C cases[] = {{I2cStatus::Nack, DrvStatus::Nack},
                     {I2cStatus::Timeout, DrvStatus::Timeout},
                     {I2cStatus::Error, DrvStatus::Bus},
                     {I2cStatus::Short, DrvStatus::Short}};
  for (const C& c : cases) {
    Rig r;
    r.bmp.begin(kT0);
    r.bus.fail_next(c.bus);
    Bmp280Sample s;
    TEST_ASSERT_EQUAL(c.drv, r.bmp.read(kT0 + 50000, s));
    TEST_ASSERT_TRUE(std::isnan(s.p_pa));
    // Recovers on the next read without a new begin().
    TEST_ASSERT_EQUAL(DrvStatus::Ok, r.bmp.read(kT0 + 5050000, s));
  }
}

void test_short_data_read_is_rejected_at_every_length() {
  for (size_t n = 0; n < 6; ++n) {
    Rig r;
    r.bmp.begin(kT0);
    r.bus.short_read_next(n);
    Bmp280Sample s;
    TEST_ASSERT_EQUAL(DrvStatus::Short, r.bmp.read(kT0 + 50000, s));
    TEST_ASSERT_TRUE(std::isnan(s.t_c));
  }
}

void test_compensation_failure_is_range_not_garbage() {
  // Search a calibration for which the pressure maths is undefined and make
  // sure the driver surfaces it instead of publishing a number.
  Lcg rng{777};
  Bmp280Calib bad;
  bool found = false;
  for (int i = 0; i < 20000 && !found; ++i) {
    Bmp280Calib c = datasheet_calib();
    c.p1 = static_cast<uint16_t>(1 + (rng.next() >> 20));
    c.p2 = static_cast<int16_t>(rng.next() >> 8);
    c.p3 = static_cast<int16_t>(rng.next() >> 8);
    int32_t tf = 0;
    uint32_t pa = 0;
    bmp280_comp_temp(c, kAdcT, tf);
    if (!bmp280_comp_press64(c, kAdcP, tf, pa)) {
      bad = c;
      found = true;
    }
  }
  TEST_ASSERT_TRUE(found);
  Rig r(0x58, bad);
  r.bmp.begin(kT0);
  Bmp280Sample s;
  TEST_ASSERT_EQUAL(DrvStatus::Range, r.bmp.read(kT0 + 50000, s));
  TEST_ASSERT_TRUE(std::isnan(s.p_pa));
}

void test_read_tracks_changing_raw_values() {
  Rig r;
  r.bmp.begin(kT0);
  Bmp280Sample a, b;
  r.bmp.read(kT0 + 50000, a);
  r.set_raw(kAdcP - 2000, kAdcT + 4000);
  r.bmp.read(kT0 + 5050000, b);
  TEST_ASSERT_TRUE(b.p_pa > a.p_pa);
  TEST_ASSERT_TRUE(b.t_c > a.t_c);
}

}  // namespace

void run_bmp280_tests() {
  RUN_TEST(test_parse_calib_datasheet_roundtrip);
  RUN_TEST(test_parse_calib_rejects_bus_garbage);
  RUN_TEST(test_datasheet_temperature_vector);
  RUN_TEST(test_datasheet_pressure_vectors);
  RUN_TEST(test_reference_points);
  RUN_TEST(test_both_pressure_variants_agree_within_a_few_pa);
  RUN_TEST(test_temperature_monotonic_in_raw);
  RUN_TEST(test_pressure_monotonic_decreasing_in_raw);
  RUN_TEST(test_extremes_do_not_overflow);
  RUN_TEST(test_random_calibrations_never_overflow_and_zero_p1_is_rejected);
  RUN_TEST(test_begin_configures_chip_in_safe_order);
  RUN_TEST(test_begin_accepts_bmp280_chip_ids_only);
  RUN_TEST(test_begin_absent_chip);
  RUN_TEST(test_begin_bad_calibration);
  RUN_TEST(test_begin_failure_at_every_transaction);
  RUN_TEST(test_read_waits_for_first_conversion);
  RUN_TEST(test_read_returns_datasheet_example);
  RUN_TEST(test_read_before_begin_is_not_started);
  RUN_TEST(test_read_skipped_or_unready_output_is_no_data);
  RUN_TEST(test_read_failures_map_to_status);
  RUN_TEST(test_short_data_read_is_rejected_at_every_length);
  RUN_TEST(test_compensation_failure_is_range_not_garbage);
  RUN_TEST(test_read_tracks_changing_raw_values);
}
