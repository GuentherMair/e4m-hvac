#include "e4m/settings/group_unit.hpp"

#include "e4m/settings/codec_io.hpp"

namespace e4m::settings {
namespace {

constexpr int32_t kTempMin = 16;
constexpr int32_t kTempMax = 31;
constexpr int32_t kTimeoutMin = 30;
constexpr int32_t kTimeoutMax = 3600;

bool in(int32_t v, int32_t lo, int32_t hi) { return v >= lo && v <= hi; }

// Full-value view of a stored/merged value, so load and update share rules.
UnitPatch to_patch(const UnitSettings& v) {
  UnitPatch p;
  p.display_f = v.display_f;
  p.min_c = v.min_c;
  p.max_c = v.max_c;
  p.step = v.step == Step::Half ? 0.5f : 1.0f;
  p.heat_supported = v.heat_supported;
  p.led_enabled = v.led_enabled;
  p.remote_temp_timeout_s = v.remote_temp_timeout_s;
  return p;
}

}  // namespace

UnitSettings UnitCodec::defaults(const DeviceContext&) {
  return UnitSettings{};
}

void UnitCodec::validate(const Value& current, const Patch& p, Errors& errs) {
  const bool min_ok = !p.min_c || in(*p.min_c, kTempMin, kTempMax);
  const bool max_ok = !p.max_c || in(*p.max_c, kTempMin, kTempMax);
  if (!min_ok) errs.add("min_c", ErrorCode::Range);
  if (!max_ok) errs.add("max_c", ErrorCode::Range);
  if (p.step && !(*p.step == 1.0f || *p.step == 0.5f)) {
    errs.add("step", ErrorCode::Range);
  }
  if (p.remote_temp_timeout_s &&
      !in(*p.remote_temp_timeout_s, kTimeoutMin, kTimeoutMax)) {
    errs.add("remote_temp_timeout_s", ErrorCode::Range);
  }
  if (min_ok && max_ok) {
    const int32_t lo = p.min_c ? *p.min_c : current.min_c;
    const int32_t hi = p.max_c ? *p.max_c : current.max_c;
    if (hi < lo) errs.add(p.max_c ? "max_c" : "min_c", ErrorCode::Cross);
  }
}

UnitSettings UnitCodec::apply(const Value& current, const Patch& p) {
  Value v = current;
  if (p.display_f) v.display_f = *p.display_f;
  if (p.min_c) v.min_c = static_cast<uint8_t>(*p.min_c);
  if (p.max_c) v.max_c = static_cast<uint8_t>(*p.max_c);
  if (p.step) v.step = *p.step == 0.5f ? Step::Half : Step::Whole;
  if (p.heat_supported) v.heat_supported = *p.heat_supported;
  if (p.led_enabled) v.led_enabled = *p.led_enabled;
  if (p.remote_temp_timeout_s) {
    v.remote_temp_timeout_s = static_cast<uint16_t>(*p.remote_temp_timeout_s);
  }
  return v;
}

size_t UnitCodec::serialize(const Value& v, uint8_t* out, size_t cap) {
  Writer w(out, cap);
  w.boolean(v.display_f);
  w.u8(v.min_c);
  w.u8(v.max_c);
  w.u8(static_cast<uint8_t>(v.step));
  w.boolean(v.heat_supported);
  w.boolean(v.led_enabled);
  w.u16(v.remote_temp_timeout_s);
  return w.size();
}

bool UnitCodec::deserialize(uint8_t, const uint8_t* p, size_t n, Value& out) {
  Reader r(p, n);
  Value v;
  uint8_t step = 0;
  if (!(r.boolean(v.display_f) && r.u8(v.min_c) && r.u8(v.max_c) &&
        r.u8(step) && r.boolean(v.heat_supported) && r.boolean(v.led_enabled) &&
        r.u16(v.remote_temp_timeout_s)) ||
      !r.finished() || step > 1) {
    return false;
  }
  v.step = static_cast<Step>(step);
  Errors errs;
  validate(v, to_patch(v), errs);
  if (!errs.empty()) return false;
  out = v;
  return true;
}

Limits limits_from(const UnitSettings& s) {
  Limits l;
  l.min_c = s.min_c;
  l.max_c = s.max_c;
  l.step = s.step == Step::Half ? 0.5f : 1.0f;
  l.heat_supported = s.heat_supported;
  l.extended = false;
  return l;
}

}  // namespace e4m::settings
