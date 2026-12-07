#include "e4m/cn105/decoder.hpp"

namespace e4m::cn105 {

namespace {

enum class Verdict { Incomplete, Complete, BadHeader, Oversize, BadChecksum };

struct Probe {
  Verdict verdict;
  size_t total;  // frame length once N is known
};

// Judges the candidate starting at b[0] == kStart using the n bytes so far.
Probe probe(const uint8_t* b, size_t n) {
  if (n >= 3 && b[2] != kFixed2) return {Verdict::BadHeader, 0};
  if (n >= 4 && b[3] != kFixed3) return {Verdict::BadHeader, 0};
  if (n < 5) return {Verdict::Incomplete, 0};
  if (b[4] > kMaxPayload) return {Verdict::Oversize, 0};
  const size_t total = static_cast<size_t>(b[4]) + kHeaderLen + 1;
  if (n < total) return {Verdict::Incomplete, total};
  const bool ok = checksum(b, total - 1) == b[total - 1];
  return {ok ? Verdict::Complete : Verdict::BadChecksum, total};
}

}  // namespace

void Decoder::erase_front(size_t n) {
  for (size_t i = n; i < len_; ++i) buf_[i - n] = buf_[i];
  len_ -= n;
}

// Drops bytes up to the next start byte.
void Decoder::skip_to_start() {
  size_t i = 0;
  while (i < len_ && buf_[i] != kStart) ++i;
  counters_.skipped_bytes += static_cast<uint32_t>(i);
  erase_front(i);
}

// Gives up on the candidate at buf_[0] and re-scans its remaining bytes.
void Decoder::reject_start() {
  ++counters_.resyncs;
  ++counters_.skipped_bytes;
  erase_front(1);
  skip_to_start();
}

// Offset of the first later start byte whose frame is already complete.
size_t Decoder::find_inner_frame() const {
  for (size_t i = 1; i < len_; ++i) {
    if (buf_[i] == kStart &&
        probe(&buf_[i], len_ - i).verdict == Verdict::Complete) {
      return i;
    }
  }
  return 0;
}

std::optional<Frame> Decoder::feed(uint8_t byte) {
  if (len_ == 0 && byte != kStart) {
    ++counters_.skipped_bytes;
    return std::nullopt;
  }
  if (len_ == buf_.size()) {  // unreachable: candidates resolve by 38 bytes
    counters_.skipped_bytes += static_cast<uint32_t>(len_);
    len_ = 0;
    if (byte != kStart) return std::nullopt;
  }
  buf_[len_++] = byte;

  while (len_ > 0) {
    const Probe p = probe(buf_.data(), len_);
    switch (p.verdict) {
      case Verdict::Complete: {
        Frame f;
        f.type = buf_[1];
        f.len = buf_[4];
        for (size_t i = 0; i < f.len; ++i) f.payload[i] = buf_[kHeaderLen + i];
        ++counters_.frames;
        erase_front(p.total);
        skip_to_start();
        return f;
      }
      case Verdict::Incomplete: {
        const size_t inner = find_inner_frame();
        if (inner == 0) return std::nullopt;
        ++counters_.resyncs;
        counters_.skipped_bytes += static_cast<uint32_t>(inner);
        erase_front(inner);
        break;
      }
      case Verdict::BadHeader:
        ++counters_.bad_header;
        reject_start();
        break;
      case Verdict::Oversize:
        ++counters_.oversize;
        reject_start();
        break;
      case Verdict::BadChecksum:
        ++counters_.bad_checksum;
        reject_start();
        break;
    }
  }
  return std::nullopt;
}

}  // namespace e4m::cn105
