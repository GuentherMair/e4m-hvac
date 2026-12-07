#pragma once

#include <cstdint>

#include "e4m/sensors/ports.hpp"

namespace e4m::sensors {

// Pending and NotStarted are not failures: the caller just waits.
enum class DrvStatus : uint8_t {
  Ok,
  Pending,
  NotStarted,
  Nack,
  Timeout,
  Bus,
  Short,
  Crc,
  NoData,
  BadId,
  BadCalib,
  Range
};

constexpr DrvStatus to_drv(I2cStatus s) {
  switch (s) {
    case I2cStatus::Ok: return DrvStatus::Ok;
    case I2cStatus::Nack: return DrvStatus::Nack;
    case I2cStatus::Timeout: return DrvStatus::Timeout;
    case I2cStatus::Short: return DrvStatus::Short;
    case I2cStatus::Error: break;
  }
  return DrvStatus::Bus;
}

constexpr bool is_failure(DrvStatus s) {
  return s != DrvStatus::Ok && s != DrvStatus::Pending &&
         s != DrvStatus::NotStarted;
}

}  // namespace e4m::sensors
