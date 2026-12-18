#pragma once

#include <cstdint>
#include <optional>

#include "e4m/cn105/frame.hpp"
#include "e4m/product_events.hpp"

namespace e4m::cn105 {

// The two latches the unit reports in settings replies.
struct SetContext {
  bool extended_temp = false;  // write setpoint at offset 19, 0.5 C steps
  bool wide_vane_adj = false;  // OR 0x80 into the wide-vane byte
};

ConnectPacket encode_connect_request();

Packet22 encode_info_request_raw(uint8_t info_type);
inline Packet22 encode_info_request(InfoType t) {
  return encode_info_request_raw(static_cast<uint8_t>(t));
}

// Only present patch fields are flagged. nullopt (nothing to send) when the
// patch is empty or a present field cannot be encoded: enum outside its map
// or NaN setpoint. Setpoints are quantised as quantize_setpoint() does.
std::optional<Packet22> encode_set(const SettingsPatch& patch,
                                   const SetContext& ctx);

// nullopt or NaN: disable packet. Otherwise clamped to 10..41, nearest 0.5.
Packet22 encode_remote_temp(std::optional<float> celsius);

}  // namespace e4m::cn105
