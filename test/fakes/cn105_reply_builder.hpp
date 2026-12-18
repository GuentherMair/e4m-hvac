#pragma once

#include <cstdint>

#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/product_events.hpp"

// Unit-to-host packets for tests and fake heat pumps. Built from the cn105
// maps; golden-vector tests pin the byte layout independently.
namespace e4m::fakes::cn105_reply {

namespace c = e4m::cn105;

inline c::WireBytes wire(uint8_t type, const uint8_t* p, size_t n) {
  auto f = c::make_frame(type, p, n);
  return f ? c::serialize(*f) : c::WireBytes{};
}

inline c::WireBytes info_reply(uint8_t info, const uint8_t (&p)[16]) {
  uint8_t pl[16];
  for (int i = 0; i < 16; ++i) pl[i] = p[i];
  pl[0] = info;
  return wire(c::type::kInfoReply, pl, 16);
}

struct SettingsSpec {
  HvacSettings s;
  bool wide_vane_adj = false;
  bool extended = false;  // fill P[11]; P[5] is then left at 0
};

inline c::WireBytes settings_reply(const SettingsSpec& spec) {
  uint8_t p[16] = {};
  const HvacSettings& s = spec.s;
  p[3] = *c::to_wire(s.power);
  p[4] = static_cast<uint8_t>(*c::to_wire(s.mode) + (s.isee ? 0x08 : 0));
  p[6] = *c::to_wire(s.fan);
  p[7] = *c::to_wire(s.vane);
  p[10] = static_cast<uint8_t>(*c::to_wire(s.wide_vane) |
                               (spec.wide_vane_adj ? 0x80 : 0));
  if (spec.extended) {
    p[11] = *c::extended_to_wire(s.setpoint_c);
  } else {
    p[5] = *c::legacy_setpoint_to_wire(static_cast<int>(s.setpoint_c));
  }
  return info_reply(0x02, p);
}

inline c::WireBytes room_temp_reply(float celsius, bool extended) {
  uint8_t p[16] = {};
  if (extended) {
    p[6] = static_cast<uint8_t>(celsius * 2.0f + 128.0f);
  } else {
    p[3] = static_cast<uint8_t>(celsius - 10.0f);
  }
  return info_reply(0x03, p);
}

inline c::WireBytes status_reply(uint8_t hz, bool operating) {
  uint8_t p[16] = {};
  p[3] = hz;
  p[4] = operating ? 1 : 0;
  return info_reply(0x06, p);
}

// Minutes are stored in units of 10.
inline c::WireBytes timers_reply(c::TimerMode mode, unsigned on_set,
                                 unsigned off_set, unsigned on_rem,
                                 unsigned off_rem) {
  uint8_t p[16] = {};
  p[3] = *c::to_wire(mode);
  p[4] = static_cast<uint8_t>(on_set / 10);
  p[5] = static_cast<uint8_t>(off_set / 10);
  p[6] = static_cast<uint8_t>(on_rem / 10);
  p[7] = static_cast<uint8_t>(off_rem / 10);
  return info_reply(0x05, p);
}

inline c::WireBytes connect_reply() {
  const uint8_t p[1] = {0x00};
  return wire(c::type::kConnectReply, p, 1);
}

// Long form (N = 16) or the short form of the protocol doc (N = 1).
inline c::WireBytes set_ack(bool long_form) {
  uint8_t p[16] = {static_cast<uint8_t>(long_form ? 0x01 : 0x00)};
  return wire(c::type::kSetReply, p, long_form ? 16 : 1);
}

}  // namespace e4m::fakes::cn105_reply
