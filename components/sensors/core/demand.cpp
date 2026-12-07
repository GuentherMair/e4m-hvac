#include "e4m/sensors/demand.hpp"

#include <cmath>

namespace e4m::sensors {

void DemandTracker::Flag::step(uint64_t now_us, bool flip, uint64_t dwell_us) {
  if (!flip) {
    pending = false;
    return;
  }
  // Modular difference; a "negative" one means the clock stepped back.
  if (!pending || static_cast<int64_t>(now_us - since_us) < 0) {
    pending = true;
    since_us = now_us;
  }
  if (now_us - since_us >= dwell_us) {
    on = !on;
    pending = false;
  }
}

void DemandTracker::reset() {
  vent_ = Flag{};
  humid_ = Flag{};
}

void DemandTracker::update(uint64_t now_us, EnvReading& r,
                           const DemandThresholds& t) {
  const float rh = r.rh_pct;
  if (!r.valid_climate || !std::isfinite(rh)) {
    reset();
    r.ventilate = -1;
    r.humidify = -1;
    return;
  }
  const float iaq = std::isfinite(r.static_iaq) ? r.static_iaq : r.iaq;
  const bool iaq_ok = r.valid_iaq && std::isfinite(iaq);

  const bool vent_wanted =
      (iaq_ok && iaq >= t.vent_iaq_on) || rh >= t.vent_rh_on;
  const bool vent_done =
      (!iaq_ok || iaq <= t.vent_iaq_off) && rh <= t.vent_rh_off;
  const uint64_t dwell_us = uint64_t{t.dwell_s} * 1000000u;
  vent_.step(now_us, vent_.on ? vent_done : vent_wanted, dwell_us);
  humid_.step(now_us,
              humid_.on ? rh >= t.humid_rh_off : rh <= t.humid_rh_on,
              dwell_us);
  r.ventilate = vent_.on ? 1 : 0;
  r.humidify = humid_.on ? 1 : 0;
}

}  // namespace e4m::sensors
