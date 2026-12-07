#pragma once

#include <cstdint>

#include "e4m/types.hpp"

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
};

// From a settings struct that uses the `env` group's field names.
template <class Env>
DemandThresholds demand_from(const Env& e) {
  return {e.vent_iaq_on, e.vent_iaq_off, e.vent_rh_on,    e.vent_rh_off,
          e.humid_rh_on, e.humid_rh_off, e.demand_dwell_s};
}

// Two hysteresis flags that flip once their condition held for dwell_s. The
// way back is timed from the flip, so each state also lasts at least dwell_s.
class DemandTracker {
 public:
  // Call once per finished reading (after fill_derived): sets r.ventilate and
  // r.humidify. Unusable climate data resets everything and yields -1.
  void update(uint64_t now_us, EnvReading& r, const DemandThresholds& t);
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
