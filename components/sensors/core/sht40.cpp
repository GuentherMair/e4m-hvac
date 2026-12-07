#include "e4m/sensors/sht40.hpp"

#include <algorithm>

namespace e4m::sensors {

uint8_t sht40_crc8(const uint8_t* data, size_t len) {
  uint8_t crc = 0xFF;
  for (size_t i = 0; i < len; ++i) {
    crc = static_cast<uint8_t>(crc ^ data[i]);
    for (int bit = 0; bit < 8; ++bit) {
      crc = static_cast<uint8_t>((crc & 0x80) ? (crc << 1) ^ 0x31 : crc << 1);
    }
  }
  return crc;
}

float sht40_temp_c(uint16_t raw) {
  return -45.0f + 175.0f * static_cast<float>(raw) / 65535.0f;
}

float sht40_rh_pct(uint16_t raw) {
  const float rh = -6.0f + 125.0f * static_cast<float>(raw) / 65535.0f;
  return std::clamp(rh, 0.0f, 100.0f);
}

DrvStatus Sht40::start(uint64_t now_us) {
  measuring_ = false;
  const uint8_t cmd = kCmdMeasureHighPrecision;
  const DrvStatus st = to_drv(bus_.write(addr_, &cmd, 1));
  if (st != DrvStatus::Ok) return st;
  measuring_ = true;
  ready_at_us_ = now_us + kMeasureUs;
  return DrvStatus::Ok;
}

DrvStatus Sht40::read(uint64_t now_us, Sht40Sample& out) {
  if (!measuring_) return DrvStatus::NotStarted;
  if (now_us < ready_at_us_) return DrvStatus::Pending;
  measuring_ = false;
  uint8_t buf[6] = {};
  const DrvStatus st = to_drv(bus_.read(addr_, buf, sizeof buf));
  if (st != DrvStatus::Ok) return st;
  if (sht40_crc8(buf, 2) != buf[2] || sht40_crc8(buf + 3, 2) != buf[5]) {
    return DrvStatus::Crc;
  }
  out.t_c = sht40_temp_c(static_cast<uint16_t>(buf[0] << 8 | buf[1]));
  out.rh_pct = sht40_rh_pct(static_cast<uint16_t>(buf[3] << 8 | buf[4]));
  return DrvStatus::Ok;
}

}  // namespace e4m::sensors
