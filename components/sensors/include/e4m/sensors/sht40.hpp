#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/sensors/ports.hpp"
#include "e4m/sensors/status.hpp"
#include "e4m/product_events.hpp"

namespace e4m::sensors {

// CRC-8, poly 0x31, init 0xFF, per 16-bit word.
uint8_t sht40_crc8(const uint8_t* data, size_t len);
float sht40_temp_c(uint16_t raw);
float sht40_rh_pct(uint16_t raw);  // clamped to 0..100

struct Sht40Sample {
  float t_c = kNaN;
  float rh_pct = kNaN;
};

// Two-step, never sleeps: start() issues the measurement, read() fetches it
// once ready_at_us() has passed (Pending before that, no bus traffic).
class Sht40 {
 public:
  static constexpr uint8_t kDefaultAddr = 0x44;
  static constexpr uint8_t kCmdMeasureHighPrecision = 0xFD;
  static constexpr uint64_t kMeasureUs = 10000;

  explicit Sht40(II2c& bus, uint8_t addr = kDefaultAddr)
      : bus_(bus), addr_(addr) {}

  // Also serves as the presence probe: Ok means the chip acknowledged.
  DrvStatus start(uint64_t now_us);
  DrvStatus read(uint64_t now_us, Sht40Sample& out);

  bool measuring() const { return measuring_; }
  uint64_t ready_at_us() const { return ready_at_us_; }

 private:
  II2c& bus_;
  uint8_t addr_;
  bool measuring_ = false;
  uint64_t ready_at_us_ = 0;
};

}  // namespace e4m::sensors
