#pragma once

#include <cstdint>
#include <optional>

#include "e4m/sensors/demand.hpp"
#include "e4m/sensors/derived.hpp"
#include "e4m/sensors/env_sensor.hpp"
#include "e4m/types.hpp"

namespace e4m::sensors {

// Where presence changes and finished readings go (event bus in glue).
class ISensorSink {
 public:
  virtual ~ISensorSink() = default;
  virtual void on_presence(bool present, SensorKind kind) = 0;
  virtual void on_reading(const EnvReading& r) = 0;
};

struct SchedulerConfig {
  uint64_t probe_period_us = 60000000;  // retry interval while absent
  uint32_t max_failures = 3;            // consecutive failed polls -> absent
};

// Drives one IEnvSensor. Only tick() does work and it never sleeps: the
// owner sleeps until the returned time (or an earlier external wake-up).
class SensorScheduler {
 public:
  SensorScheduler(IEnvSensor& sensor, ISensorSink& sink,
                  SchedulerConfig cfg = {})
      : sensor_(sensor), sink_(sink), cfg_(cfg) {
    if (cfg_.max_failures == 0) cfg_.max_failures = 1;
  }

  // Applies to readings produced from now on.
  void set_settings(const EnvSettingsView& s) { settings_ = s; }

  // Probes, polls and reports as due; returns the next time tick() is needed.
  uint64_t tick(uint64_t now_us);
  uint64_t next_wake_us() const;
  bool present() const { return present_; }

  // Says the current presence again, and the last reading while present, to
  // consumers that subscribed after the one-shot events (SYS_BOOT_DONE).
  // Does not touch the schedule; quiet before the first tick().
  void republish();

 private:
  void probe(uint64_t now_us);
  void poll(uint64_t now_us);

  IEnvSensor& sensor_;
  ISensorSink& sink_;
  SchedulerConfig cfg_;
  EnvSettingsView settings_;
  DemandTracker demand_;
  bool started_ = false;
  bool present_ = false;
  std::optional<EnvReading> last_;
  uint32_t failures_ = 0;
  uint64_t next_probe_us_ = 0;
};

}  // namespace e4m::sensors
