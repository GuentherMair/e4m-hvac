#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace e4m::cn105 {

constexpr uint8_t kStart = 0xFC;
constexpr uint8_t kFixed2 = 0x01;
constexpr uint8_t kFixed3 = 0x30;
constexpr size_t kHeaderLen = 5;
constexpr size_t kMaxPayload = 32;
constexpr size_t kMaxFrameLen = kHeaderLen + kMaxPayload + 1;
constexpr size_t kPacketLen = 22;  // set / info / remote-temp, N = 16
constexpr size_t kConnectLen = 8;

namespace type {
constexpr uint8_t kConnectReq = 0x5A;
constexpr uint8_t kConnectReply = 0x7A;
constexpr uint8_t kSetReq = 0x41;
constexpr uint8_t kSetReply = 0x61;
constexpr uint8_t kInfoReq = 0x42;
constexpr uint8_t kInfoReply = 0x62;
}  // namespace type

enum class InfoType : uint8_t {
  Settings = 0x02,
  RoomTemp = 0x03,
  Unknown04 = 0x04,
  Timers = 0x05,
  Status = 0x06,
  Standby = 0x09,
};

// 0xFC minus the sum of the first n bytes (start byte included).
constexpr uint8_t checksum(const uint8_t* data, size_t n) {
  unsigned sum = 0;
  for (size_t i = 0; i < n; ++i) sum += data[i];
  return static_cast<uint8_t>(0xFCu - sum);
}

using Packet22 = std::array<uint8_t, kPacketLen>;
using ConnectPacket = std::array<uint8_t, kConnectLen>;

// A validated frame: header and checksum are checked, N <= kMaxPayload.
struct Frame {
  uint8_t type = 0;
  uint8_t len = 0;
  std::array<uint8_t, kMaxPayload> payload{};

  bool has(size_t i) const { return i < len; }
  // Out-of-range reads give 0; callers check has() or len first.
  uint8_t operator[](size_t i) const { return i < len ? payload[i] : 0; }
};

// Wire image of a frame of any N <= kMaxPayload.
struct WireBytes {
  std::array<uint8_t, kMaxFrameLen> data{};
  uint8_t len = 0;
};

// nullopt when n > kMaxPayload.
std::optional<Frame> make_frame(uint8_t type, const uint8_t* payload,
                                size_t n);
WireBytes serialize(const Frame& frame);

}  // namespace e4m::cn105
