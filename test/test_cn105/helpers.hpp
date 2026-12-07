#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "e4m/cn105/decoder.hpp"
#include "e4m/cn105/frame.hpp"

// Feeds a whole buffer byte by byte and collects every delivered frame.
inline std::vector<e4m::cn105::Frame> decode_all(e4m::cn105::Decoder& d,
                                                 const uint8_t* p, size_t n) {
  std::vector<e4m::cn105::Frame> out;
  for (size_t i = 0; i < n; ++i) {
    if (auto f = d.feed(p[i])) out.push_back(*f);
  }
  return out;
}

inline std::vector<e4m::cn105::Frame> decode_all(const uint8_t* p, size_t n) {
  e4m::cn105::Decoder d;
  return decode_all(d, p, n);
}

// The single frame of a known-good wire image.
inline e4m::cn105::Frame frame_of(const uint8_t* p, size_t n) {
  auto v = decode_all(p, n);
  return v.size() == 1 ? v[0] : e4m::cn105::Frame{};
}

inline bool same_frame(const e4m::cn105::Frame& a,
                       const e4m::cn105::Frame& b) {
  if (a.type != b.type || a.len != b.len) return false;
  for (size_t i = 0; i < a.len; ++i) {
    if (a.payload[i] != b.payload[i]) return false;
  }
  return true;
}
