#include "e4m/sensors/env4.hpp"

#include <algorithm>

namespace e4m::sensors {

void Env4Sensor::note_failure(Half& h, uint64_t now_us) {
  if (++h.fails < cfg_.half_fail_limit) return;
  h.present = false;
  h.fails = 0;
  h.reprobe_at_us = now_us + cfg_.reprobe_us;
}

bool Env4Sensor::begin(uint64_t now_us) {
  sht_ = Half{};
  bmp_ = Half{};
  sht_.present = sht_drv_.start(now_us) == DrvStatus::Ok;
  bmp_.present = bmp_drv_.begin(now_us) == DrvStatus::Ok;
  sht_.reprobe_at_us = bmp_.reprobe_at_us = now_us + cfg_.reprobe_us;
  failed_ = false;
  cycle_failed_ = false;
  cycle_start_us_ = now_us;
  measuring_ = sht_.present || bmp_.present;
  if (!measuring_) {
    due_us_ = now_us + cfg_.period_us;
    return false;
  }
  due_us_ = now_us;
  if (sht_.present) due_us_ = std::max(due_us_, sht_drv_.ready_at_us());
  if (bmp_.present) due_us_ = std::max(due_us_, bmp_drv_.ready_at_us());
  return true;
}

std::optional<EnvReading> Env4Sensor::poll(uint64_t now_us) {
  failed_ = false;
  if (now_us < due_us_) return std::nullopt;
  if (measuring_) return finish_cycle(now_us);
  start_cycle(now_us);
  return std::nullopt;
}

void Env4Sensor::start_cycle(uint64_t now_us) {
  cycle_failed_ = false;
  if (sht_.present) {
    if (is_failure(sht_drv_.start(now_us))) {
      note_failure(sht_, now_us);
      cycle_failed_ = true;
    }
  } else if (now_us >= sht_.reprobe_at_us) {
    sht_.present = sht_drv_.start(now_us) == DrvStatus::Ok;
    sht_.fails = 0;
    sht_.reprobe_at_us = now_us + cfg_.reprobe_us;
  }
  if (!bmp_.present && now_us >= bmp_.reprobe_at_us) {
    bmp_.present = bmp_drv_.begin(now_us) == DrvStatus::Ok;
    bmp_.fails = 0;
    bmp_.reprobe_at_us = now_us + cfg_.reprobe_us;
  }
  measuring_ = true;
  due_us_ = now_us + Sht40::kMeasureUs;
  if (bmp_.present) due_us_ = std::max(due_us_, bmp_drv_.ready_at_us());
}

std::optional<EnvReading> Env4Sensor::finish_cycle(uint64_t now_us) {
  Sht40Sample s;
  Bmp280Sample b;
  bool have_s = false;
  bool have_b = false;
  if (sht_.present) {
    const DrvStatus st = sht_drv_.read(now_us, s);
    have_s = st == DrvStatus::Ok;
    if (have_s) {
      note_ok(sht_);
    } else if (is_failure(st)) {
      note_failure(sht_, now_us);
      cycle_failed_ = true;
    }
  }
  if (bmp_.present) {
    const DrvStatus st = bmp_drv_.read(now_us, b);
    have_b = st == DrvStatus::Ok;
    if (have_b) {
      note_ok(bmp_);
    } else if (is_failure(st)) {
      note_failure(bmp_, now_us);
      cycle_failed_ = true;
    }
  }

  measuring_ = false;
  // A stall longer than a period re-anchors instead of bursting.
  cycle_start_us_ += cfg_.period_us;
  if (cycle_start_us_ <= now_us) cycle_start_us_ = now_us + cfg_.period_us;
  due_us_ = cycle_start_us_;

  if (!have_s && !have_b) {
    failed_ = cycle_failed_ || !(sht_.present || bmp_.present);
    return std::nullopt;
  }
  EnvReading r;
  r.at_us = now_us;
  if (have_s) {
    r.t_c = s.t_c;
    r.rh_pct = s.rh_pct;
  } else {
    r.t_c = b.t_c;
  }
  if (have_b) r.p_pa = b.p_pa;
  return r;
}

}  // namespace e4m::sensors
