#include "e4m/sensors/demand.hpp"

#include <algorithm>
#include <cmath>

#include "e4m/sensors/derived.hpp"

namespace e4m::sensors {
namespace {

// A wall at 80 % RH grows mould; below 45 % the air is dry enough anyway.
constexpr float kMouldRhPct = 80.0f;
constexpr float kLimitFloorPct = 45.0f;

// Modular difference: a "negative" one means the clock stepped back.
bool fresh(const DemandInputs& in, uint64_t now_us, uint32_t max_age_s) {
  if (!std::isfinite(in.outdoor_c)) return false;
  if (max_age_s == 0) return true;
  const uint64_t age = now_us - in.outdoor_at_us;
  if (static_cast<int64_t>(age) < 0) return true;
  return age <= uint64_t{max_age_s} * 1000000u;
}

}  // namespace

bool in_winter(int month, int from, int to) {
  const auto ok = [](int m) { return m >= 1 && m <= 12; };
  if (!ok(month) || !ok(from) || !ok(to)) return false;
  return from <= to ? (month >= from && month <= to)
                    : (month >= from || month <= to);
}

float wall_rh_limit_pct(float t_in_c, float t_out_c, uint8_t wall_factor_pct) {
  if (!std::isfinite(t_in_c) || !std::isfinite(t_out_c)) return kNaN;
  const float f = static_cast<float>(wall_factor_pct) / 100.0f;
  const float t_wall = t_out_c + f * (t_in_c - t_out_c);
  return kMouldRhPct * saturation_vapor_pressure_hpa(t_wall) /
         saturation_vapor_pressure_hpa(t_in_c);
}

std::optional<RhLimits> humidity_limits(const DemandThresholds& t,
                                        const DemandInputs& in,
                                        uint64_t now_us, const EnvReading& r,
                                        RhGate* why) {
  RhGate sink;
  RhGate& gate = why != nullptr ? *why : sink;
  if (t.out_src != OutdoorSource::None) {
    gate = RhGate::NoValue;
    if (!fresh(in, now_us, t.out_max_age_s)) return std::nullopt;
    // Outdoor air holds less water than the room only below its dew point.
    gate = RhGate::Unknown;
    const float dew = dew_point_c(r.t_c, r.rh_pct);
    if (!std::isfinite(dew)) return std::nullopt;
    gate = RhGate::Warm;
    if (!(in.outdoor_c < dew)) return std::nullopt;
    gate = RhGate::Unknown;
    const float wall = wall_rh_limit_pct(r.t_c, in.outdoor_c,
                                         t.wall_factor_pct);
    if (!std::isfinite(wall)) return std::nullopt;
    gate = RhGate::Active;
    const float on = std::min(std::max(wall, kLimitFloorPct),
                              static_cast<float>(t.vent_rh_on));
    return RhLimits{on, on - static_cast<float>(t.vent_rh_on - t.vent_rh_off)};
  }
  if (!t.season_on) {
    gate = RhGate::NoSource;
  } else if (in.month == 0) {
    gate = RhGate::NoClock;
  } else if (!in_winter(in.month, t.winter_from, t.winter_to)) {
    gate = RhGate::Summer;
  } else {
    gate = RhGate::Active;
    return RhLimits{static_cast<float>(t.vent_rh_on),
                    static_cast<float>(t.vent_rh_off)};
  }
  return std::nullopt;
}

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
                           const DemandThresholds& t,
                           const DemandInputs& in) {
  const float rh = r.rh_pct;
  r.outdoor_c = kNaN;
  r.rh_gate = RhGate::Unknown;
  if (!r.valid_climate || !std::isfinite(rh)) {
    reset();
    r.ventilate = -1;
    r.humidify = -1;
    return;
  }
  const float iaq = std::isfinite(r.static_iaq) ? r.static_iaq : r.iaq;
  const bool iaq_ok = r.valid_iaq && std::isfinite(iaq);

  if (t.out_src != OutdoorSource::None &&
      fresh(in, now_us, t.out_max_age_s)) {
    r.outdoor_c = in.outdoor_c;
  }
  const std::optional<RhLimits> lim =
      humidity_limits(t, in, now_us, r, &r.rh_gate);
  const bool vent_wanted =
      (iaq_ok && iaq >= t.vent_iaq_on) || (lim && rh >= lim->on);
  const bool vent_done =
      (!iaq_ok || iaq <= t.vent_iaq_off) && (!lim || rh <= lim->off);
  const uint64_t dwell_us = uint64_t{t.dwell_s} * 1000000u;
  vent_.step(now_us, vent_.on ? vent_done : vent_wanted, dwell_us);
  humid_.step(now_us,
              humid_.on ? rh >= t.humid_rh_off : rh <= t.humid_rh_on,
              dwell_us);
  r.ventilate = vent_.on ? 1 : 0;
  r.humidify = humid_.on ? 1 : 0;
}

}  // namespace e4m::sensors
