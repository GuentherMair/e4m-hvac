#include "e4m/cn105/reply.hpp"

namespace e4m::cn105 {

namespace {

// P[0] must name `want` and P[min_len - 1] must exist.
bool is_info(const Frame& f, InfoType want, size_t min_len) {
  return f.type == type::kInfoReply && f.len >= min_len &&
         f.payload[0] == static_cast<uint8_t>(want);
}

constexpr uint8_t kAdjustmentNibble = 0x8;
constexpr uint8_t kIseeAbove = 0x08;

}  // namespace

std::optional<InfoType> info_type(const Frame& f) {
  if (f.type != type::kInfoReply || f.len < 1) return std::nullopt;
  switch (f.payload[0]) {
    case 0x02: return InfoType::Settings;
    case 0x03: return InfoType::RoomTemp;
    case 0x04: return InfoType::Unknown04;
    case 0x05: return InfoType::Timers;
    case 0x06: return InfoType::Status;
    case 0x09: return InfoType::Standby;
    default: return std::nullopt;
  }
}

std::optional<SettingsReply> decode_settings(const Frame& f) {
  if (!is_info(f, InfoType::Settings, 12)) return std::nullopt;
  SettingsReply r;
  auto note = [&r](bool mapped) {
    if (!mapped) ++r.unmapped;
  };

  r.power = from_wire<Power>(f[3]);
  note(r.power.has_value());

  const uint8_t mode_byte = f[4];
  const bool isee = mode_byte > kIseeAbove;
  r.mode = from_wire<Mode>(static_cast<uint8_t>(isee ? mode_byte - kIseeAbove
                                                     : mode_byte));
  note(r.mode.has_value());
  if (r.mode) r.isee = isee;

  // The extended byte, when present, replaces the legacy one entirely.
  if (f[11] != 0) {
    r.setpoint_c = extended_setpoint_from_wire(f[11]);
    r.extended_temp = r.setpoint_c.has_value();
  } else if (auto c = legacy_setpoint_from_wire(f[5])) {
    r.setpoint_c = static_cast<float>(*c);
  }
  note(r.setpoint_c.has_value());

  r.fan = from_wire<Fan>(f[6]);
  note(r.fan.has_value());
  r.vane = from_wire<Vane>(f[7]);
  note(r.vane.has_value());

  r.wide_vane_adj = (f[10] >> 4) == kAdjustmentNibble;
  r.wide_vane = from_wire<WideVane>(f[10] & 0x0F);
  note(r.wide_vane.has_value());
  return r;
}

std::optional<RoomTempReply> decode_room_temp(const Frame& f) {
  if (!is_info(f, InfoType::RoomTemp, 7)) return std::nullopt;
  RoomTempReply r;
  if (f[6] != 0) {
    if (f[6] >= 128) {
      r.temp_c = static_cast<float>(f[6] - 128) / 2.0f;
      r.from_extended = true;
    }
  } else if (f[3] <= 31) {
    r.temp_c = static_cast<float>(10 + f[3]);
  }
  if (!r.temp_c) r.unmapped = 1;
  return r;
}

std::optional<StatusReply> decode_status(const Frame& f) {
  if (!is_info(f, InfoType::Status, 5)) return std::nullopt;
  StatusReply r;
  r.compressor_hz = f[3];
  r.operating = f[4] != 0;
  return r;
}

std::optional<TimersReply> decode_timers(const Frame& f) {
  if (!is_info(f, InfoType::Timers, 8)) return std::nullopt;
  TimersReply r;
  r.mode = from_wire<TimerMode>(f[3]);
  if (!r.mode) r.unmapped = 1;
  // Wire unit is 10 minutes: on-set, off-set, on-remaining, off-remaining.
  r.on_set_min = static_cast<uint16_t>(f[4] * 10);
  r.off_set_min = static_cast<uint16_t>(f[5] * 10);
  r.on_remaining_min = static_cast<uint16_t>(f[6] * 10);
  r.off_remaining_min = static_cast<uint16_t>(f[7] * 10);
  return r;
}

}  // namespace e4m::cn105
