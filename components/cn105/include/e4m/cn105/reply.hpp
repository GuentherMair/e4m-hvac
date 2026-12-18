#pragma once

#include <cstdint>
#include <optional>

#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/product_events.hpp"

namespace e4m::cn105 {

// Classification of a validated frame.
inline bool is_connect_reply(const Frame& f) {
  return f.type == type::kConnectReply;
}
// Any 61 frame of any length counts, as the unit's real N is unknown.
inline bool is_set_ack(const Frame& f) { return f.type == type::kSetReply; }
// 62 frame whose P[0] is a known info type.
std::optional<InfoType> info_type(const Frame& f);

// Each field is nullopt when its wire byte is unmapped; `unmapped` counts
// those fields. A decoder returns nullopt as a whole when the frame is not
// of its kind or its payload is too short.
struct SettingsReply {
  std::optional<Power> power;
  std::optional<Mode> mode;
  std::optional<bool> isee;  // engaged with a mapped mode
  std::optional<float> setpoint_c;
  std::optional<Fan> fan;
  std::optional<Vane> vane;
  std::optional<WideVane> wide_vane;
  // Latches observed in this reply. The caller keeps extended_temp sticky
  // (never cleared until reboot); wide_vane_adj is overwritten every time.
  bool extended_temp = false;
  bool wide_vane_adj = false;
  uint8_t unmapped = 0;
};
std::optional<SettingsReply> decode_settings(const Frame& f);

struct RoomTempReply {
  std::optional<float> temp_c;  // extended field preferred when non-zero
  bool from_extended = false;
  uint8_t unmapped = 0;
};
std::optional<RoomTempReply> decode_room_temp(const Frame& f);

struct StatusReply {
  uint8_t compressor_hz = 0;
  bool operating = false;
};
std::optional<StatusReply> decode_status(const Frame& f);

struct TimersReply {
  std::optional<TimerMode> mode;
  uint16_t on_set_min = 0;
  uint16_t off_set_min = 0;
  uint16_t on_remaining_min = 0;
  uint16_t off_remaining_min = 0;
  uint8_t unmapped = 0;
};
std::optional<TimersReply> decode_timers(const Frame& f);

}  // namespace e4m::cn105
