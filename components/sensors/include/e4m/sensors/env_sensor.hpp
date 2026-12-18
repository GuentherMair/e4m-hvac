#pragma once

#include <cstdint>
#include <optional>

#include "e4m/product_events.hpp"

namespace e4m::sensors {

// Never blocks beyond one I2C transaction burst; the owner sleeps until
// next_due_us(). poll() fills measured fields only (derived: fill_derived).
class IEnvSensor {
 public:
  virtual ~IEnvSensor() = default;
  virtual SensorKind kind() const = 0;
  // Probe and configure; true if the sensor answered.
  virtual bool begin(uint64_t now_us) = 0;
  // nullopt = no new reading yet, or a failure (see last_poll_failed()).
  virtual std::optional<EnvReading> poll(uint64_t now_us) = 0;
  virtual uint64_t next_due_us() const = 0;
  virtual bool last_poll_failed() const = 0;
};

}  // namespace e4m::sensors
