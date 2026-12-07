#pragma once

#include "e4m/sensors/config.hpp"

#if defined(E4M_SENSOR_BME688) && !defined(E4M_BSEC2)

#include <cstdint>

#include "bme68x_io.hpp"
#include "e4m/sensors/bme688.hpp"

namespace e4m::sensors {

// Raw BME688 without BSEC2: forced mode, one measurement per period, gas
// heater 320 C for 150 ms. Never waits for a measurement: run() triggers,
// and the next run() (at next_due_us()) fetches the result.
class Bme688Raw final : public IBme688Backend {
 public:
  static constexpr uint64_t kPeriodUs = 5000000;
  static constexpr uint16_t kHeaterC = 320;
  static constexpr uint16_t kHeaterMs = 150;

  explicit Bme688Raw(II2c& bus) { link_.bus = &bus; }

  bool begin(uint64_t now_us) override;
  BackendStatus run(uint64_t now_us, Bme688Output& out) override;
  uint64_t next_due_us() const override { return due_us_; }

 private:
  enum class Phase : uint8_t { Trigger, Fetch };

  BackendStatus trigger(uint64_t now_us);
  BackendStatus fetch(uint64_t now_us, Bme688Output& out);
  void schedule_next(uint64_t now_us);

  Bme68xLink link_;
  bme68x_dev dev_{};
  bme68x_conf conf_{};
  bme68x_heatr_conf heater_{};
  Phase phase_ = Phase::Trigger;
  uint32_t meas_us_ = 0;
  uint8_t retries_ = 0;
  uint64_t due_us_ = 0;
  uint64_t cycle_us_ = 0;
};

}  // namespace e4m::sensors

#endif
