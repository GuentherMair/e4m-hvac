#pragma once

#include <cstdint>

#include "e4m/sensors/ports.hpp"
#include "e4m/sensors/status.hpp"
#include "e4m/product_events.hpp"

namespace e4m::sensors {

// Trimming parameters, registers 0x88..0x9F (little endian).
struct Bmp280Calib {
  uint16_t t1 = 0;
  int16_t t2 = 0, t3 = 0;
  uint16_t p1 = 0;
  int16_t p2 = 0, p3 = 0, p4 = 0, p5 = 0, p6 = 0, p7 = 0, p8 = 0, p9 = 0;
};
constexpr size_t kBmp280CalibBytes = 24;

// False for blocks a missing or glitching chip returns (all 0x00/0xFF, or a
// zero T1/P1 that would divide by zero).
bool bmp280_parse_calib(const uint8_t* raw24, Bmp280Calib& out);

// Datasheet 3.11.3 integer algorithms, evaluated in 64 bit so no input can
// overflow. adc values are the 20-bit raw readings (out of range saturates).
// Temperature in 0.01 C; t_fine feeds the pressure functions.
int32_t bmp280_comp_temp(const Bmp280Calib& c, int32_t adc_t, int32_t& t_fine);
// 32-bit variant: Pa, lower accuracy (about +-3 Pa); false if undefined.
bool bmp280_comp_press32(const Bmp280Calib& c, int32_t adc_p, int32_t t_fine,
                         uint32_t& pa);
// 64-bit variant: Pa in Q24.8 (divide by 256); false if undefined.
bool bmp280_comp_press64(const Bmp280Calib& c, int32_t adc_p, int32_t t_fine,
                         uint32_t& pa_q24_8);

struct Bmp280Sample {
  float t_c = kNaN;
  float p_pa = kNaN;
};

// Normal mode, T x2, P x16, IIR x16, standby 500 ms; the chip free-runs and
// read() returns its latest filtered result in a single bus transaction.
class Bmp280 {
 public:
  static constexpr uint8_t kDefaultAddr = 0x76;
  // Longest conversion at T x2 / P x16 is about 43 ms.
  static constexpr uint64_t kFirstSampleUs = 50000;

  explicit Bmp280(II2c& bus, uint8_t addr = kDefaultAddr)
      : bus_(bus), addr_(addr) {}

  // Probe (chip id), read calibration, configure.
  DrvStatus begin(uint64_t now_us);
  DrvStatus read(uint64_t now_us, Bmp280Sample& out);

  bool configured() const { return configured_; }
  uint64_t ready_at_us() const { return ready_at_us_; }

 private:
  II2c& bus_;
  uint8_t addr_;
  bool configured_ = false;
  uint64_t ready_at_us_ = 0;
  Bmp280Calib calib_;
};

}  // namespace e4m::sensors
