#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "e4m/bus.hpp"
#include "e4m/events.hpp"

// Latest-value events: the bus keeps one slot per id and queues only a
// payload-free notification, at most one at a time. Pure; the lock (a
// spinlock on the target) is a template parameter.
namespace e4m::bus {

struct LatestId {
  Base base;
  int32_t id;
  uint8_t size;  // payload size, from the payload type
};

template <class E, class P>
constexpr LatestId latest_id(E id) {
  static_assert(is_event_payload_v<P>);
  return {base_of<E>(), static_cast<int32_t>(id),
          static_cast<uint8_t>(sizeof(P))};
}

// Every consumer of these only stores or forwards the newest value. Never
// add commands, results, packets, links or one-shot events here.
inline constexpr LatestId kLatest[] = {
    latest_id<HvacEvent, HvacSettingsEvt>(HvacEvent::Settings),
    latest_id<HvacEvent, HvacStatusEvt>(HvacEvent::Status),
    latest_id<SensorEvent, SensorReading>(SensorEvent::Reading),
    latest_id<NetEvent, NetRssi>(NetEvent::Rssi),
};
inline constexpr size_t kLatestCount = sizeof kLatest / sizeof kLatest[0];

static_assert(kLatest[0].size == sizeof(HvacSettingsEvt));
static_assert(kLatest[1].size == sizeof(HvacStatusEvt));
static_assert(kLatest[2].size == sizeof(SensorReading));
static_assert(kLatest[3].size == sizeof(NetRssi));

// Index into kLatest, or -1 when the id is delivered as a normal event.
constexpr int latest_index(Base base, int32_t id) {
  for (size_t i = 0; i < kLatestCount; ++i) {
    if (kLatest[i].base == base && kLatest[i].id == id) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

constexpr size_t latest_size(Base base, int32_t id) {
  const int i = latest_index(base, id);
  return i < 0 ? 0 : kLatest[i].size;
}

namespace detail {
// Slots start on 8 byte boundaries: some payloads hold 64 bit fields.
constexpr size_t slot_offset(size_t index) {
  size_t off = 0;
  for (size_t i = 0; i < index; ++i) off += (kLatest[i].size + 7u) & ~size_t{7};
  return off;
}
}  // namespace detail

inline constexpr size_t kLatestBytes = detail::slot_offset(kLatestCount);

// `Lock` has enter() and exit(). It is held only around a slot copy, never
// during a post or a handler call.
template <class Lock>
class LatestStore {
 public:
  enum class Write : uint8_t {
    NotLatest,   // a normal event: post it with its payload
    BadSize,     // wrong size or no data: drop it
    Absorbed,    // a notification is already queued: nothing to post
    PostNeeded,  // queue a notification without payload
  };

  explicit LatestStore(Lock& lock) : lock_(lock) {}

  Write write(Base base, int32_t id, const void* data, size_t size) {
    const int i = latest_index(base, id);
    if (i < 0) return Write::NotLatest;
    if (data == nullptr || size != kLatest[i].size) return Write::BadSize;
    lock_.enter();
    std::memcpy(buf_ + detail::slot_offset(static_cast<size_t>(i)), data, size);
    lock_.exit();
    if (pending_[i].exchange(true, std::memory_order_acq_rel)) {
      coalesced_.fetch_add(1, std::memory_order_relaxed);
      return Write::Absorbed;
    }
    return Write::PostNeeded;
  }

  // The notification is gone (the post failed, or the loop took it out of
  // its queue): the next write must queue a new one. Without this a base
  // with no subscriber yet would leave the flag set for good.
  void clear_pending(Base base, int32_t id) {
    const int i = latest_index(base, id);
    if (i >= 0) pending_[i].store(false, std::memory_order_release);
  }

  // Dispatch side, once per subscriber. The flag is cleared in the same
  // critical section as the copy: a write that lands after it posts again,
  // a write before it is in the copy.
  bool take(Base base, int32_t id, void* out, size_t& size) {
    const int i = latest_index(base, id);
    if (i < 0) return false;
    const size_t n = kLatest[i].size;
    lock_.enter();
    pending_[i].store(false, std::memory_order_seq_cst);
    std::memcpy(out, buf_ + detail::slot_offset(static_cast<size_t>(i)), n);
    lock_.exit();
    size = n;
    return true;
  }

  uint32_t coalesced() const {
    return coalesced_.load(std::memory_order_relaxed);
  }

 private:
  Lock& lock_;
  alignas(8) uint8_t buf_[kLatestBytes] = {};
  std::atomic<bool> pending_[kLatestCount] = {};
  std::atomic<uint32_t> coalesced_{0};
};

}  // namespace e4m::bus
