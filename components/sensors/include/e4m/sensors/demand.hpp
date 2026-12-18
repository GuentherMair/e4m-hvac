#pragma once

#include <cstdint>
#include <optional>

#include "e4m/product_events.hpp"

// Ventilation / humidifier demand from the indoor readings (sensors.md).
namespace e4m::sensors {

// Live-changeable; the defaults are those of the `env` settings group.
struct DemandThresholds {
  uint16_t vent_iaq_on = 150;
  uint16_t vent_iaq_off = 100;
  uint8_t vent_rh_on = 60;
  uint8_t vent_rh_off = 53;
  uint8_t humid_rh_on = 37;
  uint8_t humid_rh_off = 44;
  uint16_t dwell_s = 900;
  // When humidity may switch `ventilate`: with an outdoor source only while
  // its value is fresh, else only inside the season, else never.
  OutdoorSource out_src = OutdoorSource::None;
  uint8_t wall_factor_pct = 70;  // coldest wall: how far from outdoor to room
  uint32_t out_max_age_s = 7200;  // 0 = a value never goes stale
  // Warmer or colder spells than the months suggest are not recognised.
  bool season_on = false;
  uint8_t winter_from = 11;  // months, inclusive; from > to wraps the year
  uint8_t winter_to = 3;
};

// From a settings struct that uses the `env` group's field names.
template <class Env>
DemandThresholds demand_from(const Env& e) {
  return {e.vent_iaq_on,
          e.vent_iaq_off,
          e.vent_rh_on,
          e.vent_rh_off,
          e.humid_rh_on,
          e.humid_rh_off,
          e.demand_dwell_s,
          static_cast<OutdoorSource>(static_cast<uint8_t>(e.out_src)),
          e.wall_factor_pct,
          static_cast<uint32_t>(e.out_max_age_min) * 60u,
          e.season_on,
          e.winter_from,
          e.winter_to};
}

// What changes outside the readings.
struct DemandInputs {
  float outdoor_c = kNaN;       // NaN = no value yet
  uint64_t outdoor_at_us = 0;   // when it arrived
  uint8_t month = 0;            // local month 1..12; 0 = clock not set
};

// Winter months from..to inclusive, wrapping over New Year when from > to.
// False for a month or bound outside 1..12 (month 0 = no clock).
bool in_winter(int month, int from, int to);

// Room RH at which a wall `wall_factor_pct` of the way from the outdoor to
// the room temperature reaches 80 % RH: the mould threshold. NaN for
// non-finite temperatures.
float wall_rh_limit_pct(float t_in_c, float t_out_c, uint8_t wall_factor_pct);

// Humidity thresholds in force for `ventilate`; nullopt = humidity does not
// switch the flag right now. `why`, if given, gets the reason either way.
struct RhLimits {
  float on;
  float off;
};
std::optional<RhLimits> humidity_limits(const DemandThresholds& t,
                                        const DemandInputs& in,
                                        uint64_t now_us, const EnvReading& r,
                                        RhGate* why = nullptr);

// Two hysteresis flags that flip once their condition held for dwell_s. The
// way back is timed from the flip, so each state also lasts at least dwell_s.
class DemandTracker {
 public:
  // Call once per finished reading (after fill_derived): sets r.ventilate,
  // r.humidify, r.outdoor_c and r.rh_gate. Unusable climate data resets everything and
  // yields -1.
  void update(uint64_t now_us, EnvReading& r, const DemandThresholds& t,
              const DemandInputs& in = {});
  void reset();

 private:
  struct Flag {
    bool on = false;
    bool pending = false;  // the flip condition holds since since_us
    uint64_t since_us = 0;
    void step(uint64_t now_us, bool flip, uint64_t dwell_us);
  };

  Flag vent_;
  Flag humid_;
};

}  // namespace e4m::sensors
