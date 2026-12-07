#include "e4m/cn105/frame.hpp"

namespace e4m::cn105 {

std::optional<Frame> make_frame(uint8_t type, const uint8_t* payload,
                                size_t n) {
  if (n > kMaxPayload || (n > 0 && payload == nullptr)) return std::nullopt;
  Frame f;
  f.type = type;
  f.len = static_cast<uint8_t>(n);
  for (size_t i = 0; i < n; ++i) f.payload[i] = payload[i];
  return f;
}

WireBytes serialize(const Frame& frame) {
  const size_t n = frame.len < kMaxPayload ? frame.len : kMaxPayload;
  WireBytes w;
  w.data[0] = kStart;
  w.data[1] = frame.type;
  w.data[2] = kFixed2;
  w.data[3] = kFixed3;
  w.data[4] = static_cast<uint8_t>(n);
  for (size_t i = 0; i < n; ++i) w.data[kHeaderLen + i] = frame.payload[i];
  w.data[kHeaderLen + n] = checksum(w.data.data(), kHeaderLen + n);
  w.len = static_cast<uint8_t>(kHeaderLen + n + 1);
  return w;
}

}  // namespace e4m::cn105
