#include "e4m/sensors/scheduler.hpp"

#include <algorithm>

#include "e4m/units/local_time.hpp"

namespace e4m::sensors {

uint64_t SensorScheduler::tick(uint64_t now_us) {
  if (!started_) {
    started_ = true;
    next_probe_us_ = now_us;
  }
  if (!present_) {
    if (now_us >= next_probe_us_) probe(now_us);
  } else if (now_us >= sensor_.next_due_us()) {
    poll(now_us);
  }
  return next_wake_us();
}

uint64_t SensorScheduler::next_wake_us() const {
  return present_ ? sensor_.next_due_us() : next_probe_us_;
}

void SensorScheduler::republish() {
  if (!started_) return;
  sink_.on_presence(present_, sensor_.kind());
  if (present_ && last_) sink_.on_reading(*last_);
}

void SensorScheduler::probe(uint64_t now_us) {
  // Anchored to the schedule; a stall re-anchors instead of catching up.
  next_probe_us_ += cfg_.probe_period_us;
  if (next_probe_us_ <= now_us) next_probe_us_ = now_us + cfg_.probe_period_us;
  if (!sensor_.begin(now_us)) return;
  present_ = true;
  failures_ = 0;
  sink_.on_presence(true, sensor_.kind());
}

void SensorScheduler::poll(uint64_t now_us) {
  std::optional<EnvReading> r = sensor_.poll(now_us);
  if (r) {
    failures_ = 0;
    fill_derived(*r, settings_);
    DemandInputs in = inputs_;
    if (units::clock_valid(utc_s_)) {
      in.month = units::local_time(settings_.tz, utc_s_).month;
    }
    demand_.update(now_us, *r, settings_.demand, in);
    last_ = *r;
    sink_.on_reading(*r);
    return;
  }
  if (!sensor_.last_poll_failed()) return;
  if (++failures_ < cfg_.max_failures) return;
  present_ = false;
  last_.reset();
  demand_.reset();
  failures_ = 0;
  next_probe_us_ = now_us + cfg_.probe_period_us;
  sink_.on_presence(false, sensor_.kind());
}

}  // namespace e4m::sensors
