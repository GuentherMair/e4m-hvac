#include "e4m/sensors/bme688.hpp"

#include <cmath>

namespace e4m::sensors {

namespace {

float finite_or_nan(float v) { return std::isfinite(v) ? v : kNaN; }

float prefer(float compensated, float raw) {
  return std::isfinite(compensated) ? compensated : finite_or_nan(raw);
}

}  // namespace

bool Bme688Sensor::begin(uint64_t now_us) {
  failed_ = false;
  return backend_.begin(now_us);
}

std::optional<EnvReading> Bme688Sensor::poll(uint64_t now_us) {
  failed_ = false;
  if (now_us < backend_.next_due_us()) return std::nullopt;
  Bme688Output o;
  switch (backend_.run(now_us, o)) {
    case BackendStatus::NoData:
      return std::nullopt;
    case BackendStatus::Failed:
      failed_ = true;
      return std::nullopt;
    case BackendStatus::Sample:
      break;
  }

  EnvReading r;
  r.at_us = now_us;
  r.t_c = prefer(o.t_comp_c, o.t_raw_c);
  r.rh_pct = prefer(o.rh_comp_pct, o.rh_raw_pct);
  r.p_pa = finite_or_nan(o.p_pa);
  r.gas_ohm = finite_or_nan(o.gas_ohm);
  r.iaq_accuracy = o.iaq_accuracy;
  if (o.iaq_accuracy >= kIaqMinAccuracy && o.iaq_accuracy <= 3) {
    r.iaq = finite_or_nan(o.iaq);
    r.static_iaq = finite_or_nan(o.static_iaq);
    r.co2eq_ppm = finite_or_nan(o.co2eq_ppm);
    r.bvoc_ppm = finite_or_nan(o.bvoc_ppm);
    r.gas_pct = finite_or_nan(o.gas_pct);
  }
  return r;
}

}  // namespace e4m::sensors
