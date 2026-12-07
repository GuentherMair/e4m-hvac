#pragma once

#include <cstddef>
#include <cstdint>

namespace e4m::bus {

// tools/check.sh reads kSubscriberCapacity from this file and compares it
// with the number of bus::subscribe( call sites (worst boot: all of them).
inline constexpr size_t kSubscriberCapacity = 32;
inline constexpr size_t kMinSubscriberHeadroom = 4;

enum class Headroom : uint8_t { Ok, Low, Full };

constexpr Headroom headroom(size_t used,
                            size_t capacity = kSubscriberCapacity) {
  if (used >= capacity) return Headroom::Full;
  return capacity - used < kMinSubscriberHeadroom ? Headroom::Low
                                                  : Headroom::Ok;
}

}  // namespace e4m::bus
