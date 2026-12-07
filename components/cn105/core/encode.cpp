#include "e4m/cn105/encode.hpp"

#include "e4m/cn105/maps.hpp"

namespace e4m::cn105 {

namespace {

constexpr uint8_t kCmdSet = 0x01;
constexpr uint8_t kCmdRemoteTemp = 0x07;
constexpr size_t kChecksumAt = kPacketLen - 1;

Packet22 blank(uint8_t frame_type, uint8_t command) {
  Packet22 p{};
  p[0] = kStart;
  p[1] = frame_type;
  p[2] = kFixed2;
  p[3] = kFixed3;
  p[4] = 0x10;
  p[5] = command;
  return p;
}

void seal(Packet22& p) { p[kChecksumAt] = checksum(p.data(), kChecksumAt); }

}  // namespace

ConnectPacket encode_connect_request() {
  ConnectPacket p = {kStart, type::kConnectReq, kFixed2, kFixed3,
                     0x02,   0xCA,              0x01,    0x00};
  p[7] = checksum(p.data(), 7);
  return p;
}

Packet22 encode_info_request_raw(uint8_t info_type) {
  Packet22 p = blank(type::kInfoReq, info_type);
  seal(p);
  return p;
}

std::optional<Packet22> encode_set(const SettingsPatch& patch,
                                   const SetContext& ctx) {
  if (patch.empty()) return std::nullopt;
  Packet22 p = blank(type::kSetReq, kCmdSet);
  uint8_t flags1 = 0;
  uint8_t flags2 = 0;

  if (patch.power) {
    const auto w = to_wire(*patch.power);
    if (!w) return std::nullopt;
    flags1 |= 0x01;
    p[8] = *w;
  }
  if (patch.mode) {
    const auto w = to_wire(*patch.mode);
    if (!w) return std::nullopt;
    flags1 |= 0x02;
    p[9] = *w;
  }
  if (patch.setpoint_c) {
    const auto q = quantize_setpoint(*patch.setpoint_c, ctx.extended_temp);
    if (!q) return std::nullopt;
    const auto w = ctx.extended_temp
                       ? extended_to_wire(*q)
                       : legacy_setpoint_to_wire(static_cast<int>(*q));
    if (!w) return std::nullopt;
    flags1 |= 0x04;
    p[ctx.extended_temp ? 19 : 10] = *w;
  }
  if (patch.fan) {
    const auto w = to_wire(*patch.fan);
    if (!w) return std::nullopt;
    flags1 |= 0x08;
    p[11] = *w;
  }
  if (patch.vane) {
    const auto w = to_wire(*patch.vane);
    if (!w) return std::nullopt;
    flags1 |= 0x10;
    p[12] = *w;
  }
  if (patch.wide_vane) {
    const auto w = to_wire(*patch.wide_vane);
    if (!w) return std::nullopt;
    flags2 |= 0x01;
    p[18] = static_cast<uint8_t>(*w | (ctx.wide_vane_adj ? 0x80 : 0x00));
  }

  p[6] = flags1;
  p[7] = flags2;
  seal(p);
  return p;
}

Packet22 encode_remote_temp(std::optional<float> celsius) {
  Packet22 p = blank(type::kSetReq, kCmdRemoteTemp);
  const auto q = celsius ? quantize_remote_temp(*celsius) : std::nullopt;
  if (q) {
    const int half = static_cast<int>(*q * 2.0f);  // 20..82
    p[6] = 0x01;
    p[7] = static_cast<uint8_t>(half - 17);  // 3 + (T - 10) * 2
    p[8] = static_cast<uint8_t>(half + 128);
  } else {
    p[8] = 0x80;
  }
  seal(p);
  return p;
}

}  // namespace e4m::cn105
