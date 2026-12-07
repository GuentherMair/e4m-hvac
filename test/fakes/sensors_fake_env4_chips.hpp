#pragma once

#include <cstdint>

#include "sensors_fake_i2c.hpp"

namespace e4m::fakes {

// Chip images for an ENV IV on a FakeI2c. SHT40 answers 25.0 C / 49.0 %RH;
// the BMP280 carries the datasheet calibration and raw values (25.08 C,
// 100653.25 Pa).
inline constexpr uint8_t kEnv4ShtAddr = 0x44;
inline constexpr uint8_t kEnv4BmpAddr = 0x76;
inline constexpr int32_t kEnv4BmpAdcT = 519888;
inline constexpr int32_t kEnv4BmpAdcP = 415148;

inline void attach_sht40(FakeI2c& bus) {
  bus.attach(kEnv4ShtAddr);
  bus.on_command(kEnv4ShtAddr, 0xFD, {0x66, 0x66, 0x93, 0x70, 0xA3, 0x15});
}

inline void attach_bmp280(FakeI2c& bus) {
  static const uint8_t kCalib[24] = {
      0x70, 0x6B, 0x43, 0x67, 0x18, 0xFC, 0x7D, 0x8E, 0x43, 0xD6, 0xD0, 0x0B,
      0x27, 0x0B, 0x8C, 0x00, 0xF9, 0xFF, 0x8C, 0x3C, 0xF8, 0xC6, 0x70, 0x17};
  const int32_t p = kEnv4BmpAdcP;
  const int32_t t = kEnv4BmpAdcT;
  const uint8_t raw[6] = {
      static_cast<uint8_t>(p >> 12), static_cast<uint8_t>(p >> 4),
      static_cast<uint8_t>((p & 0xF) << 4), static_cast<uint8_t>(t >> 12),
      static_cast<uint8_t>(t >> 4), static_cast<uint8_t>((t & 0xF) << 4)};
  bus.attach(kEnv4BmpAddr);
  bus.set_reg(kEnv4BmpAddr, 0xD0, 0x58);
  bus.set_regs(kEnv4BmpAddr, 0x88, kCalib, 24);
  bus.set_regs(kEnv4BmpAddr, 0xF7, raw, 6);
}

}  // namespace e4m::fakes
