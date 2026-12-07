#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/logbus/entry.hpp"
#include "e4m/logbus/redact.hpp"

namespace e4m::logbus {

// Byte-budget ring. Each record: seq (4) t_us (8) level (1) len (1) text.
// Capacity bounds headers plus text together.
template <std::size_t Capacity = kDefaultLogBytes>
class LogRing {
 public:
  static constexpr std::size_t kHeaderBytes = 14;
  static_assert(Capacity >= kHeaderBytes + kMaxLineChars,
                "LogRing must fit one maximal line");

  explicit LogRing(uint32_t first_seq = 1) : next_seq_(first_seq) {}

  // Returns the new entry's seq. Evicts oldest entries until it fits.
  uint32_t push(Level level, std::string_view text, uint64_t t_us) {
    char line[kMaxLineChars];
    const std::size_t n = prepare_line(text, line);
    const std::size_t rec = kHeaderBytes + n;
    while (Capacity - used_ < rec) evict_oldest();

    const uint32_t seq = next_seq_++;
    const std::size_t base = used_;  // offset of the new record from head_
    put_u32(base, seq);
    put_u64(base + 4, t_us);
    put_at(base + 12, static_cast<unsigned char>(level));
    put_at(base + 13, static_cast<unsigned char>(n));
    for (std::size_t i = 0; i < n; ++i) {
      put_at(base + kHeaderBytes + i, static_cast<unsigned char>(line[i]));
    }
    used_ += rec;
    return seq;
  }

  // Calls visit(const Entry&) for entries with seq > since (wrap-safe), oldest
  // first. The visitor must not push. Returns the number visited.
  template <typename Visitor>
  std::size_t snapshot(uint32_t since_seq, Visitor&& visit) const {
    std::size_t visited = 0;
    std::size_t off = 0;
    while (off < used_) {
      const uint32_t seq = get_u32(off);
      const std::size_t len = get_at(off + 13);
      if (after(seq, since_seq)) {
        char text[kMaxLineChars];
        for (std::size_t i = 0; i < len; ++i) {
          text[i] = static_cast<char>(get_at(off + kHeaderBytes + i));
        }
        const Entry e{seq, get_u64(off + 4),
                      static_cast<Level>(get_at(off + 12)),
                      std::string_view(text, len)};
        visit(e);
        ++visited;
      }
      off += kHeaderBytes + len;
    }
    return visited;
  }

  // Seq of the oldest retained entry; the next seq when empty.
  uint32_t oldest_seq() const {
    return used_ == 0 ? next_seq_ : get_u32(0);
  }

  // Seq of the newest entry ever pushed (0 before the first push).
  uint32_t newest_seq() const { return next_seq_ - 1; }

  // Entries evicted for space, saturating at UINT32_MAX.
  uint32_t dropped_count() const { return dropped_; }

  // Drops all entries and resets dropped_count. Seq keeps counting.
  void clear() {
    head_ = 0;
    used_ = 0;
    dropped_ = 0;
  }

 private:
  static bool after(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b) > 0;
  }

  std::size_t pos(std::size_t off) const {
    const std::size_t p = head_ + off;
    return p >= Capacity ? p - Capacity : p;
  }
  void put_at(std::size_t off, unsigned char v) { buf_[pos(off)] = v; }
  unsigned char get_at(std::size_t off) const { return buf_[pos(off)]; }

  void put_u32(std::size_t off, uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) {
      put_at(off + i, static_cast<unsigned char>(v >> (8 * i)));
    }
  }
  void put_u64(std::size_t off, uint64_t v) {
    for (std::size_t i = 0; i < 8; ++i) {
      put_at(off + i, static_cast<unsigned char>(v >> (8 * i)));
    }
  }
  uint32_t get_u32(std::size_t off) const {
    uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
      v |= static_cast<uint32_t>(get_at(off + i)) << (8 * i);
    }
    return v;
  }
  uint64_t get_u64(std::size_t off) const {
    uint64_t v = 0;
    for (std::size_t i = 0; i < 8; ++i) {
      v |= static_cast<uint64_t>(get_at(off + i)) << (8 * i);
    }
    return v;
  }

  void evict_oldest() {
    const std::size_t rec = kHeaderBytes + get_at(13);
    head_ = pos(rec);
    used_ -= rec;
    if (dropped_ != UINT32_MAX) ++dropped_;
  }

  unsigned char buf_[Capacity] = {};
  std::size_t head_ = 0;
  std::size_t used_ = 0;
  uint32_t next_seq_;
  uint32_t dropped_ = 0;
};

}  // namespace e4m::logbus
