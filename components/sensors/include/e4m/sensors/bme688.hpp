#pragma once

#include <cstdint>
#include <optional>

#include "e4m/sensors/env_sensor.hpp"
#include "e4m/product_events.hpp"

namespace e4m::sensors {

// One measurement cycle as the glue (Bosch BME68x API, optionally BSEC2)
// delivers it. NaN = not delivered in this cycle.
struct Bme688Output {
  float t_raw_c = kNaN;
  float rh_raw_pct = kNaN;
  float p_pa = kNaN;
  float gas_ohm = kNaN;
  // BSEC2 heat-compensated values; preferred when present.
  float t_comp_c = kNaN;
  float rh_comp_pct = kNaN;
  // BSEC2 estimates; accuracy 0xFF = no IAQ in this build.
  float iaq = kNaN;
  float static_iaq = kNaN;
  float co2eq_ppm = kNaN;
  float bvoc_ppm = kNaN;
  float gas_pct = kNaN;
  uint8_t iaq_accuracy = 0xFF;
};

enum class BackendStatus : uint8_t { NoData, Sample, Failed };

// Seam for the vendor glue. Pure interface: the BME68x/BSEC2 code lives in
// src/ and implements it; run() performs at most one bus burst.
class IBme688Backend {
 public:
  virtual ~IBme688Backend() = default;
  virtual bool begin(uint64_t now_us) = 0;
  virtual BackendStatus run(uint64_t now_us, Bme688Output& out) = 0;
  virtual uint64_t next_due_us() const = 0;
};

// IAQ estimates are reported only from this accuracy on (spec: omit until
// valid); the accuracy itself is always passed through so UIs can show it.
constexpr uint8_t kIaqMinAccuracy = 2;

class Bme688Sensor final : public IEnvSensor {
 public:
  explicit Bme688Sensor(IBme688Backend& backend) : backend_(backend) {}

  SensorKind kind() const override { return SensorKind::Bme688; }
  bool begin(uint64_t now_us) override;
  std::optional<EnvReading> poll(uint64_t now_us) override;
  uint64_t next_due_us() const override { return backend_.next_due_us(); }
  bool last_poll_failed() const override { return failed_; }

 private:
  IBme688Backend& backend_;
  bool failed_ = false;
};

}  // namespace e4m::sensors
