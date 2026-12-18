#pragma once

#include <cstdint>
#include <optional>

#include "e4m/sensors/bmp280.hpp"
#include "e4m/sensors/env_sensor.hpp"
#include "e4m/sensors/ports.hpp"
#include "e4m/sensors/sht40.hpp"
#include "e4m/product_events.hpp"

namespace e4m::sensors {

struct Env4Config {
  uint64_t period_us = 5000000;
  // A half that stopped answering is probed again this often.
  uint64_t reprobe_us = 60000000;
  // Consecutive failed cycles before a half counts as gone.
  uint8_t half_fail_limit = 3;
};

// ENV IV: SHT40 (T, RH) + BMP280 (T, p). Either half may be missing; only
// the fields of the halves that answered are filled. Temperature comes from
// the SHT40 when it answers (coherent with RH), else from the BMP280.
// Cycles are anchored to the begin() time, so late polls do not drift.
class Env4Sensor final : public IEnvSensor {
 public:
  explicit Env4Sensor(II2c& bus, Env4Config cfg = {})
      : cfg_(cfg), sht_drv_(bus), bmp_drv_(bus) {}

  SensorKind kind() const override { return SensorKind::Env4; }
  bool begin(uint64_t now_us) override;
  std::optional<EnvReading> poll(uint64_t now_us) override;
  uint64_t next_due_us() const override { return due_us_; }
  bool last_poll_failed() const override { return failed_; }

  bool sht_present() const { return sht_.present; }
  bool bmp_present() const { return bmp_.present; }

 private:
  struct Half {
    bool present = false;
    uint8_t fails = 0;
    uint64_t reprobe_at_us = 0;
  };

  void start_cycle(uint64_t now_us);
  std::optional<EnvReading> finish_cycle(uint64_t now_us);
  void note_ok(Half& h) { h.fails = 0; }
  void note_failure(Half& h, uint64_t now_us);

  Env4Config cfg_;
  Sht40 sht_drv_;
  Bmp280 bmp_drv_;
  Half sht_;
  Half bmp_;
  bool measuring_ = false;
  bool cycle_failed_ = false;
  bool failed_ = false;
  uint64_t cycle_start_us_ = 0;
  uint64_t due_us_ = 0;
};

}  // namespace e4m::sensors
