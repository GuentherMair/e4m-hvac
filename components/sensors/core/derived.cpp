#include "e4m/sensors/derived.hpp"

#include <algorithm>
#include <cmath>

namespace e4m::sensors {

namespace {

constexpr float kMagnusA = 17.62f;
constexpr float kMagnusB = 243.12f;

// Sensor-agnostic envelope: BMP280/BME688 are the narrowest at -40..85 C
// and 300..1100 hPa.
constexpr float kSensorTMinC = -40.0f;
constexpr float kSensorTMaxC = 85.0f;
constexpr float kSensorPMinPa = 30000.0f;
constexpr float kSensorPMaxPa = 110000.0f;

bool in_derived_range(float t_c, float rh_pct) {
  return std::isfinite(t_c) && std::isfinite(rh_pct) && t_c >= -45.0f &&
         t_c <= 60.0f && rh_pct >= 1.0f && rh_pct <= 100.0f;
}

bool within(float v, float lo, float hi) {
  return std::isfinite(v) && v >= lo && v <= hi;
}

}  // namespace

float saturation_vapor_pressure_hpa(float t_c) {
  if (!std::isfinite(t_c) || t_c < -100.0f || t_c > 100.0f) return kNaN;
  return 6.112f * std::exp(kMagnusA * t_c / (kMagnusB + t_c));
}

float dew_point_c(float t_c, float rh_pct) {
  if (!in_derived_range(t_c, rh_pct)) return kNaN;
  const float g =
      std::log(rh_pct / 100.0f) + kMagnusA * t_c / (kMagnusB + t_c);
  return kMagnusB * g / (kMagnusA - g);
}

float abs_humidity_gm3(float t_c, float rh_pct) {
  if (!in_derived_range(t_c, rh_pct)) return kNaN;
  const float es_hpa = saturation_vapor_pressure_hpa(t_c);
  return 216.7f * (rh_pct / 100.0f * es_hpa) / (273.15f + t_c);
}

float sea_level_pressure_pa(float p_pa, float altitude_m) {
  if (!std::isfinite(p_pa) || p_pa <= 0.0f) return kNaN;
  if (!within(altitude_m, kAltitudeMinM, kAltitudeMaxM)) return kNaN;
  return p_pa / std::pow(1.0f - altitude_m / 44330.0f, 5.255f);
}

float apply_temp_offset(float t_c, float offset_c) {
  if (!std::isfinite(t_c)) return kNaN;
  if (!std::isfinite(offset_c)) return t_c;
  return t_c + std::clamp(offset_c, kTempOffsetMinC, kTempOffsetMaxC);
}

float rh_at_ambient_pct(float t_meas_c, float rh_meas_pct, float t_amb_c) {
  if (!std::isfinite(rh_meas_pct)) return kNaN;
  // Magnus is undefined near -243 C; nothing real is that cold.
  const bool usable = std::isfinite(t_meas_c) && std::isfinite(t_amb_c) &&
                      t_meas_c > -200.0f && t_amb_c > -200.0f &&
                      t_meas_c < 200.0f && t_amb_c < 200.0f;
  if (!usable) return rh_meas_pct;
  const float ratio = std::exp(kMagnusA * t_meas_c / (kMagnusB + t_meas_c) -
                               kMagnusA * t_amb_c / (kMagnusB + t_amb_c));
  return std::clamp(rh_meas_pct * ratio, 0.0f, 100.0f);
}

void fill_derived(EnvReading& r, const EnvSettingsView& s) {
  r.valid_climate = within(r.t_c, kSensorTMinC, kSensorTMaxC) &&
                    within(r.rh_pct, 0.0f, 100.0f) &&
                    within(r.p_pa, kSensorPMinPa, kSensorPMaxPa);
  const float t_meas = r.t_c;
  r.t_c = apply_temp_offset(t_meas, s.temp_offset_c);
  if (std::isfinite(t_meas) && r.t_c != t_meas) {
    r.rh_pct = rh_at_ambient_pct(t_meas, r.rh_pct, r.t_c);
  }
  r.dew_point_c = dew_point_c(r.t_c, r.rh_pct);
  r.abs_humidity_gm3 = abs_humidity_gm3(r.t_c, r.rh_pct);
  r.valid_iaq = r.iaq_accuracy >= 2 && r.iaq_accuracy <= 3 &&
                std::isfinite(r.iaq);
}

}  // namespace e4m::sensors
