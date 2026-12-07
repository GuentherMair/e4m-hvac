#include <unity.h>

#include <cstddef>

#include "e4m/board.hpp"
#include "e4m/bus.hpp"
#include "e4m/bus_capacity.hpp"
#include "e4m/bus_stats.hpp"
#include "e4m/rtos.hpp"

namespace {

using e4m::bus::Headroom;
using e4m::bus::headroom;

struct Case {
  const char* name;
  size_t used;
  size_t capacity;
  Headroom expect;
};

}  // namespace

// The worst boot (pending-verify image) subscribes 25 times; the capacity
// must keep the margin the CI guard in tools/check.sh enforces.
void test_capacity_constants_keep_their_margin() {
  static_assert(e4m::bus::kSubscriberCapacity >= 32);
  static_assert(e4m::bus::kMinSubscriberHeadroom >= 4);
  static_assert(e4m::rtos::kQueueAppEvents >= 64);
  static_assert(e4m::bus::kCriticalWaitMs >= 100);
  TEST_ASSERT_TRUE(25 + e4m::bus::kMinSubscriberHeadroom <=
                   e4m::bus::kSubscriberCapacity);
}

void test_headroom_table() {
  const Case cases[] = {
      {"empty", 0, 32, Headroom::Ok},
      {"worst boot today", 25, 32, Headroom::Ok},
      {"exactly the minimum headroom", 28, 32, Headroom::Ok},
      {"one below the minimum", 29, 32, Headroom::Low},
      {"one free", 31, 32, Headroom::Low},
      {"full", 32, 32, Headroom::Full},
      {"overfull is full", 40, 32, Headroom::Full},
      {"zero capacity", 0, 0, Headroom::Full},
      {"old capacity with the 25 subscriptions", 25, 24, Headroom::Full},
  };
  for (const Case& c : cases) {
    const Headroom got = headroom(c.used, c.capacity);
    TEST_ASSERT_EQUAL_INT_MESSAGE(static_cast<int>(c.expect),
                                  static_cast<int>(got), c.name);
  }
}

void test_headroom_defaults_to_the_real_capacity() {
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(Headroom::Ok),
      static_cast<int>(headroom(e4m::bus::kSubscriberCapacity -
                                e4m::bus::kMinSubscriberHeadroom)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Headroom::Full),
                        static_cast<int>(
                            headroom(e4m::bus::kSubscriberCapacity)));
}

void test_stats_default_to_zero() {
  const e4m::bus::Stats s;
  TEST_ASSERT_EQUAL_UINT32(0, s.posted);
  TEST_ASSERT_EQUAL_UINT32(0, s.dropped);
  TEST_ASSERT_EQUAL_UINT32(0, s.subscribers_used);
  TEST_ASSERT_EQUAL_UINT32(0, s.subscribers_capacity);
}
