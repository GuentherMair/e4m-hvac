#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/logbus/entry.hpp"
#include "e4m/logbus/redact.hpp"
#include "e4m/logbus/ring.hpp"

namespace e4m::logbus {

class LevelFilter {
 public:
  explicit LevelFilter(Level min = Level::Info) : min_(min) {}
  void set_min(Level min) { min_ = min; }
  Level min() const { return min_; }
  bool allows(Level level) const {
    return static_cast<uint8_t>(level) <= static_cast<uint8_t>(min_);
  }

 private:
  Level min_;
};

// Filter, then redact, then store in the ring and fan out to sinks.
template <std::size_t Capacity = kDefaultLogBytes>
class Bus {
 public:
  static constexpr std::size_t kMaxSinks = 4;

  // False for null, a duplicate, or no free slot.
  bool add_sink(ILogSink* sink) {
    if (sink == nullptr) return false;
    for (ILogSink* s : sinks_) {
      if (s == sink) return false;
    }
    for (ILogSink*& s : sinks_) {
      if (s == nullptr) {
        s = sink;
        return true;
      }
    }
    return false;
  }

  void remove_sink(ILogSink* sink) {
    for (ILogSink*& s : sinks_) {
      if (sink != nullptr && s == sink) s = nullptr;
    }
  }

  void set_level(Level level) { filter_.set_min(level); }
  Level level() const { return filter_.min(); }

  void log(Level level, std::string_view text, uint64_t t_us) {
    if (!filter_.allows(level)) return;
    char line[kMaxLineChars];
    const std::size_t n = prepare_line(text, line);
    const std::string_view stored(line, n);
    const uint32_t seq = ring_.push(level, stored, t_us);
    const Entry entry{seq, t_us, level, stored};
    for (ILogSink* s : sinks_) {
      if (s != nullptr) s->on_line(entry);
    }
  }

  const LogRing<Capacity>& ring() const { return ring_; }

 private:
  LevelFilter filter_;
  LogRing<Capacity> ring_;
  ILogSink* sinks_[kMaxSinks] = {};
};

}  // namespace e4m::logbus
