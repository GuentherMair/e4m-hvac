#pragma once

#include <cstdint>
#include <deque>
#include <utility>

#include "e4m/sensors/bme688.hpp"

namespace e4m::fakes {

// Scripted IBme688Backend: each run() consumes one queued step.
class FakeBme688Backend final : public sensors::IBme688Backend {
 public:
  struct Step {
    sensors::BackendStatus status;
    sensors::Bme688Output out;
  };

  bool begin(uint64_t now_us) override {
    ++begin_calls;
    last_begin_us = now_us;
    return plugged;
  }

  sensors::BackendStatus run(uint64_t now_us,
                             sensors::Bme688Output& out) override {
    ++run_calls;
    last_run_us = now_us;
    if (steps.empty()) return sensors::BackendStatus::NoData;
    Step s = steps.front();
    steps.pop_front();
    if (s.status == sensors::BackendStatus::Sample) out = s.out;
    return s.status;
  }

  uint64_t next_due_us() const override { return due_us; }

  void push(sensors::BackendStatus st, const sensors::Bme688Output& o = {}) {
    steps.push_back({st, o});
  }

  bool plugged = true;
  uint64_t due_us = 0;
  std::deque<Step> steps;
  int begin_calls = 0;
  int run_calls = 0;
  uint64_t last_begin_us = 0;
  uint64_t last_run_us = 0;
};

}  // namespace e4m::fakes
