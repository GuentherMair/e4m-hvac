#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "e4m/cn105/frame.hpp"

namespace e4m::cn105 {

struct DecoderCounters {
  uint32_t frames = 0;         // valid frames delivered
  uint32_t bad_checksum = 0;   // complete candidate, wrong checksum
  uint32_t bad_header = 0;     // offset 2/3 not 01 30
  uint32_t oversize = 0;       // N > kMaxPayload
  uint32_t resyncs = 0;        // candidates abandoned, for any reason
  uint32_t skipped_bytes = 0;  // bytes dropped outside delivered frames
};

// Byte-stream decoder with a fixed buffer and no heap. Rules:
// - a candidate starts at 0xFC and is rejected as soon as offset 2/3 or N is
//   wrong; bytes already consumed are re-scanned for a new start byte;
// - the frame that completes first wins, so a truncated candidate cannot
//   hold back a later valid frame (one byte completes at most one frame).
class Decoder {
 public:
  std::optional<Frame> feed(uint8_t byte);

  template <typename Fn>
  void feed(const uint8_t* data, size_t n, Fn&& on_frame) {
    for (size_t i = 0; i < n; ++i) {
      if (auto f = feed(data[i])) on_frame(*f);
    }
  }

  // Drops a partial frame; counters are kept.
  void reset() { len_ = 0; }
  const DecoderCounters& counters() const { return counters_; }
  size_t buffered() const { return len_; }

 private:
  void erase_front(size_t n);
  void skip_to_start();
  void reject_start();
  size_t find_inner_frame() const;

  std::array<uint8_t, kMaxFrameLen> buf_{};
  size_t len_ = 0;  // buf_[0] is kStart whenever len_ > 0
  DecoderCounters counters_{};
};

}  // namespace e4m::cn105
