#pragma once

#include "e4m/sensors/config.hpp"

#ifdef E4M_SENSOR_BME688

#include <cstdint>

#include "e4m/sensors/ports.hpp"

extern "C" {
#include "bme68x.h"
}

namespace e4m::sensors {

// What the SensorAPI callbacks need to reach the chip.
struct Bme68xLink {
  II2c* bus = nullptr;
  uint8_t addr = 0;
};

// Probes 0x77 (ENV Pro), then 0x76; on success `dev` is initialised (chip id
// checked, calibration read) and `link.addr` is the address that answered.
bool bme68x_open(bme68x_dev& dev, Bme68xLink& link);

}  // namespace e4m::sensors

#endif  // E4M_SENSOR_BME688
