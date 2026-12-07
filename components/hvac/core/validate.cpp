#include "e4m/hvac/validate.hpp"

#include <cmath>

#include "e4m/cn105/maps.hpp"
#include "e4m/units/convert.hpp"

namespace e4m::hvac {

namespace {

template <typename E>
bool encodable(const std::optional<E>& v) {
  return !v || cn105::to_wire(*v).has_value();
}

VetResult reject(CmdReason why) {
  VetResult r;
  r.reject = why;
  return r;
}

}  // namespace

VetResult vet_patch(const SettingsPatch& in, const Limits& limits,
                    bool extended) {
  if (in.empty()) return reject(CmdReason::Invalid);
  if (!encodable(in.power) || !encodable(in.mode) || !encodable(in.fan) ||
      !encodable(in.vane) || !encodable(in.wide_vane)) {
    return reject(CmdReason::Invalid);
  }
  if (in.setpoint_c && !std::isfinite(*in.setpoint_c)) {
    return reject(CmdReason::Invalid);
  }
  if (in.mode && *in.mode == Mode::Heat && !limits.heat_supported) {
    return reject(CmdReason::Unsupported);
  }

  VetResult out;
  out.patch = in;
  if (in.setpoint_c) {
    Limits eff = limits;
    eff.step = (limits.step == 0.5f && extended) ? 0.5f : 1.0f;
    const auto norm = units::normalize_setpoint(*in.setpoint_c, eff);
    if (!norm) return reject(CmdReason::Range);
    // The hardware range may be narrower than the configured limits.
    const auto held = cn105::quantize_setpoint(*norm, extended);
    if (!held || *held != *norm) return reject(CmdReason::Range);
    out.patch.setpoint_c = *norm;
  }
  return out;
}

}  // namespace e4m::hvac
