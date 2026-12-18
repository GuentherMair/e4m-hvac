#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "e4m/settings/device_context.hpp"
#include "e4m/settings/result.hpp"
#include "e4m/product_events.hpp"

// PRODUCT group (HVAC unit). Platform code must not include this header.
namespace e4m::settings {

enum class Step : uint8_t { Whole = 0, Half = 1 };

struct UnitSettings {
  bool display_f = false;
  uint8_t min_c = 16;
  uint8_t max_c = 31;
  Step step = Step::Whole;
  bool heat_supported = true;
  bool led_enabled = true;
  uint16_t remote_temp_timeout_s = 300;

  friend bool operator==(const UnitSettings& a, const UnitSettings& b) {
    return a.display_f == b.display_f && a.min_c == b.min_c &&
           a.max_c == b.max_c && a.step == b.step &&
           a.heat_supported == b.heat_supported &&
           a.led_enabled == b.led_enabled &&
           a.remote_temp_timeout_s == b.remote_temp_timeout_s;
  }
};

// Absent = keep. Numbers are wide so out-of-range input stays representable.
struct UnitPatch {
  std::optional<bool> display_f;
  std::optional<int32_t> min_c;
  std::optional<int32_t> max_c;
  std::optional<float> step;  // 1 or 0.5
  std::optional<bool> heat_supported;
  std::optional<bool> led_enabled;
  std::optional<int32_t> remote_temp_timeout_s;
};

using UnitPublic = UnitSettings;  // no secrets in this group
inline UnitPublic public_view(const UnitSettings& v) { return v; }

struct UnitCodec {
  using Value = UnitSettings;
  using Patch = UnitPatch;
  using Public = UnitPublic;
  static constexpr ConfigGroup kGroup = kUnitGroup;
  static constexpr const char* kKey = "unit";
  static constexpr uint8_t kVersion = 1;
  static constexpr size_t kMaxPayload = 8;

  static Value defaults(const DeviceContext&);
  static void validate(const Value& current, const Patch& patch, Errors& errs);
  static Value apply(const Value& current, const Patch& patch);
  static size_t serialize(const Value& v, uint8_t* out, size_t cap);
  static bool deserialize(uint8_t version, const uint8_t* p, size_t n,
                          Value& out);
  static Public public_view(const Value& v) { return v; }
};

// `extended` stays false: only the HVAC link can learn the unit's encoding.
Limits limits_from(const UnitSettings& s);

}  // namespace e4m::settings
