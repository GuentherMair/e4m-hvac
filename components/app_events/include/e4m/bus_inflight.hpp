#pragma once

#include <atomic>
#include <cstdint>

namespace e4m::bus {

// Events and heap payload bytes between a post and the start of dispatch,
// with their high-water marks. Safe for any number of posting tasks.
class Inflight {
 public:
  // Call before the post: the event may be dispatched at once.
  void enter(uint32_t bytes) {
    raise(events_, peak_events_, 1);
    raise(bytes_, peak_bytes_, bytes);
  }

  // A failed post, or the start of dispatch. Never goes below zero.
  void leave(uint32_t bytes) {
    lower(events_, 1);
    lower(bytes_, bytes);
  }

  uint32_t events() const { return events_.load(std::memory_order_relaxed); }
  uint32_t bytes() const { return bytes_.load(std::memory_order_relaxed); }
  uint32_t peak_events() const {
    return peak_events_.load(std::memory_order_relaxed);
  }
  uint32_t peak_bytes() const {
    return peak_bytes_.load(std::memory_order_relaxed);
  }

 private:
  static void raise(std::atomic<uint32_t>& level, std::atomic<uint32_t>& peak,
                    uint32_t by) {
    const uint32_t now = level.fetch_add(by, std::memory_order_relaxed) + by;
    uint32_t seen = peak.load(std::memory_order_relaxed);
    while (now > seen && !peak.compare_exchange_weak(
                             seen, now, std::memory_order_relaxed)) {
    }
  }

  static void lower(std::atomic<uint32_t>& level, uint32_t by) {
    uint32_t cur = level.load(std::memory_order_relaxed);
    while (!level.compare_exchange_weak(cur, cur > by ? cur - by : 0,
                                        std::memory_order_relaxed)) {
    }
  }

  std::atomic<uint32_t> events_{0};
  std::atomic<uint32_t> bytes_{0};
  std::atomic<uint32_t> peak_events_{0};
  std::atomic<uint32_t> peak_bytes_{0};
};

}  // namespace e4m::bus
