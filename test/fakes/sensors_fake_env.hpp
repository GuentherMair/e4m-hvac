#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "e4m/ports.hpp"
#include "e4m/sensors/env_sensor.hpp"
#include "e4m/sensors/scheduler.hpp"
#include "e4m/product_events.hpp"

namespace e4m::fakes {

// Scripted IEnvSensor: a steady 23 C / 50 % / 101325 Pa source on an
// anchored period. `plugged` and `failing` model hot-plug and NACK bursts.
class FakeEnvSensor final : public sensors::IEnvSensor {
 public:
  explicit FakeEnvSensor(uint64_t period_us = 5000000,
                         SensorKind k = SensorKind::Env4)
      : period_us_(period_us), kind_(k) {
    sample.t_c = 23.0f;
    sample.rh_pct = 50.0f;
    sample.p_pa = 101325.0f;
  }

  SensorKind kind() const override { return kind_; }

  bool begin(uint64_t now_us) override {
    begin_times.push_back(now_us);
    failed_ = false;
    if (!plugged) return false;
    next_due_ = now_us;
    return true;
  }

  std::optional<EnvReading> poll(uint64_t now_us) override {
    failed_ = false;
    if (now_us < next_due_) return std::nullopt;
    poll_times.push_back(now_us);
    next_due_ += period_us_;
    if (next_due_ <= now_us) next_due_ = now_us + period_us_;
    if (!plugged || failing) {
      failed_ = true;
      return std::nullopt;
    }
    if (quiet) return std::nullopt;
    EnvReading r = sample;
    r.at_us = now_us;
    return r;
  }

  uint64_t next_due_us() const override { return next_due_; }
  bool last_poll_failed() const override { return failed_; }

  bool plugged = true;
  bool failing = false;  // present but every poll fails (NACK burst)
  bool quiet = false;    // present, no new data, no failure
  EnvReading sample;
  std::vector<uint64_t> begin_times;
  std::vector<uint64_t> poll_times;

 private:
  uint64_t period_us_;
  SensorKind kind_;
  uint64_t next_due_ = 0;
  bool failed_ = false;
};

struct SinkEvent {
  bool is_presence;
  uint64_t at_us;  // clock time the sink was called
  bool present;
  SensorKind kind;
  EnvReading reading;
};

class RecordingSink final : public sensors::ISensorSink {
 public:
  explicit RecordingSink(const IClock& clock) : clock_(clock) {}

  void on_presence(bool present, SensorKind kind) override {
    events.push_back({true, clock_.now_us(), present, kind, {}});
  }
  void on_reading(const EnvReading& r) override {
    events.push_back({false, clock_.now_us(), false, SensorKind::None, r});
    ++readings;
  }

  std::vector<bool> presence_sequence() const {
    std::vector<bool> out;
    for (const auto& e : events) {
      if (e.is_presence) out.push_back(e.present);
    }
    return out;
  }
  const SinkEvent* last_reading() const {
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
      if (!it->is_presence) return &*it;
    }
    return nullptr;
  }

  std::vector<SinkEvent> events;
  size_t readings = 0;

 private:
  const IClock& clock_;
};

}  // namespace e4m::fakes
