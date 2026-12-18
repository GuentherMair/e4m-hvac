#pragma once

#include "e4m/sensors/demand.hpp"
#include "e4m/product_events.hpp"
#include "e4m/units/local_time.hpp"

namespace e4m::sensors {

struct EnvSettingsView {
  float temp_offset_c = 0.0f;  // -10..+10
  float altitude_m = 0.0f;     // -500..+5000
  DemandThresholds demand;
  units::TzRule tz;  // turns the wall clock into the month for the season
};

constexpr float kTempOffsetMinC = -10.0f;
constexpr float kTempOffsetMaxC = 10.0f;
constexpr float kAltitudeMinM = -500.0f;
constexpr float kAltitudeMaxM = 5000.0f;

// Magnus saturation vapour pressure over water; NaN for a non-finite or
// absurd (below -100 C, above 100 C) temperature.
float saturation_vapor_pressure_hpa(float t_c);

// Magnus. Valid for -45..60 C and RH 1..100, otherwise (or non-finite) NaN.
float dew_point_c(float t_c, float rh_pct);
float abs_humidity_gm3(float t_c, float rh_pct);

// p0 = p / (1 - h / 44330)^5.255; NaN when p or h is invalid.
float sea_level_pressure_pa(float p_pa, float altitude_m);

// Offset is clamped to its setting range; non-finite offset counts as 0.
float apply_temp_offset(float t_c, float offset_c);

// RH of the same air at ambient T: rh * es(t_meas) / es(t_amb), clamped to
// 0..100. Unchanged when a temperature is unusable; NaN when rh is.
float rh_at_ambient_pct(float t_meas_c, float rh_meas_pct, float t_amb_c);

// Call once per raw reading. A non-zero offset turns T and RH into ambient
// values (RH bit-identical at offset 0); dew point and absolute humidity use
// those. valid_climate checks the raw values; valid_iaq needs accuracy 2..3.
void fill_derived(EnvReading& r, const EnvSettingsView& s);

}  // namespace e4m::sensors
