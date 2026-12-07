#include "e4m/settings/group_env.hpp"

#include <cmath>

#include "e4m/settings/codec_io.hpp"

namespace e4m::settings {
namespace {

constexpr int32_t kAltMin = -500;
constexpr int32_t kAltMax = 5000;

bool in_range(const char* field, const std::optional<int32_t>& v, int32_t lo,
              int32_t hi, Errors& errs) {
  if (!v || (*v >= lo && *v <= hi)) return true;
  errs.add(field, ErrorCode::Range);
  return false;
}

struct Bound {
  const char* field;
  const std::optional<int32_t>& patch;
  int32_t current;
};

// The pair must stay strictly ordered; the `_off` field is blamed when sent.
void check_order(const Bound& off, const Bound& on, bool off_below,
                 Errors& errs) {
  const int32_t a = off.patch.value_or(off.current);
  const int32_t b = on.patch.value_or(on.current);
  if (off_below ? a < b : a > b) return;
  errs.add(off.patch ? off.field : on.field, ErrorCode::Cross);
}

int16_t to_tenths(float c) {
  return static_cast<int16_t>(std::lround(c * 10.0f));
}
float from_tenths(int16_t t) { return static_cast<float>(t) / 10.0f; }

EnvPatch to_patch(const EnvSettings& v) {
  EnvPatch p;
  p.temp_offset_c = v.temp_offset_c;
  p.altitude_m = v.altitude_m;
  p.vent_iaq_on = v.vent_iaq_on;
  p.vent_iaq_off = v.vent_iaq_off;
  p.vent_rh_on = v.vent_rh_on;
  p.vent_rh_off = v.vent_rh_off;
  p.humid_rh_on = v.humid_rh_on;
  p.humid_rh_off = v.humid_rh_off;
  p.demand_dwell_s = v.demand_dwell_s;
  return p;
}

}  // namespace

EnvSettings EnvCodec::defaults(const DeviceContext&) { return EnvSettings{}; }

void EnvCodec::validate(const Value& cur, const Patch& p, Errors& errs) {
  if (p.temp_offset_c) {
    const float v = *p.temp_offset_c;
    if (!std::isfinite(v) || v < -10.0f || v > 10.0f) {
      errs.add("temp_offset_c", ErrorCode::Range);
    } else if (std::fabs(v * 10.0f - std::round(v * 10.0f)) > 0.001f) {
      errs.add("temp_offset_c", ErrorCode::Format);
    }
  }
  in_range("altitude_m", p.altitude_m, kAltMin, kAltMax, errs);

  const Bound iaq_on{"vent_iaq_on", p.vent_iaq_on, cur.vent_iaq_on};
  const Bound iaq_off{"vent_iaq_off", p.vent_iaq_off, cur.vent_iaq_off};
  const Bound rh_on{"vent_rh_on", p.vent_rh_on, cur.vent_rh_on};
  const Bound rh_off{"vent_rh_off", p.vent_rh_off, cur.vent_rh_off};
  const Bound hum_on{"humid_rh_on", p.humid_rh_on, cur.humid_rh_on};
  const Bound hum_off{"humid_rh_off", p.humid_rh_off, cur.humid_rh_off};
  // Both are range checked; order only between two in-range values.
  const auto both = [&errs](const Bound& a, int32_t a_min, int32_t a_max,
                            const Bound& b, int32_t b_min, int32_t b_max) {
    const bool a_ok = in_range(a.field, a.patch, a_min, a_max, errs);
    const bool b_ok = in_range(b.field, b.patch, b_min, b_max, errs);
    return a_ok && b_ok;
  };
  if (both(iaq_on, 50, 400, iaq_off, 25, 350)) {
    check_order(iaq_off, iaq_on, true, errs);
  }
  if (both(rh_on, 50, 90, rh_off, 40, 85)) {
    check_order(rh_off, rh_on, true, errs);
  }
  if (both(hum_on, 15, 50, hum_off, 20, 60)) {
    check_order(hum_off, hum_on, false, errs);
  }
  in_range("demand_dwell_s", p.demand_dwell_s, 0, 3600, errs);
}

EnvSettings EnvCodec::apply(const Value& current, const Patch& p) {
  Value v = current;
  if (p.temp_offset_c) {
    v.temp_offset_c = from_tenths(to_tenths(*p.temp_offset_c));
  }
  if (p.altitude_m) v.altitude_m = static_cast<int16_t>(*p.altitude_m);
  const auto u16 = [](const std::optional<int32_t>& from, uint16_t& to) {
    if (from) to = static_cast<uint16_t>(*from);
  };
  const auto u8 = [](const std::optional<int32_t>& from, uint8_t& to) {
    if (from) to = static_cast<uint8_t>(*from);
  };
  u16(p.vent_iaq_on, v.vent_iaq_on);
  u16(p.vent_iaq_off, v.vent_iaq_off);
  u8(p.vent_rh_on, v.vent_rh_on);
  u8(p.vent_rh_off, v.vent_rh_off);
  u8(p.humid_rh_on, v.humid_rh_on);
  u8(p.humid_rh_off, v.humid_rh_off);
  u16(p.demand_dwell_s, v.demand_dwell_s);
  return v;
}

size_t EnvCodec::serialize(const Value& v, uint8_t* out, size_t cap) {
  Writer w(out, cap);
  w.i16(to_tenths(v.temp_offset_c));
  w.i16(v.altitude_m);
  w.u16(v.vent_iaq_on);
  w.u16(v.vent_iaq_off);
  w.u8(v.vent_rh_on);
  w.u8(v.vent_rh_off);
  w.u8(v.humid_rh_on);
  w.u8(v.humid_rh_off);
  w.u16(v.demand_dwell_s);
  return w.size();
}

bool EnvCodec::deserialize(uint8_t version, const uint8_t* p, size_t n,
                           Value& out) {
  Reader r(p, n);
  int16_t tenths = 0;
  Value v;
  if (!(r.i16(tenths) && r.i16(v.altitude_m))) return false;
  if (version >= 2 &&
      !(r.u16(v.vent_iaq_on) && r.u16(v.vent_iaq_off) &&
        r.u8(v.vent_rh_on) && r.u8(v.vent_rh_off) && r.u8(v.humid_rh_on) &&
        r.u8(v.humid_rh_off) && r.u16(v.demand_dwell_s))) {
    return false;
  }
  if (!r.finished()) return false;
  v.temp_offset_c = from_tenths(tenths);
  Errors errs;
  validate(v, to_patch(v), errs);
  if (!errs.empty()) return false;
  out = v;
  return true;
}

}  // namespace e4m::settings
