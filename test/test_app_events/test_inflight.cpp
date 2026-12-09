#include <unity.h>

#include <cstdint>
#include <initializer_list>

#include "e4m/bus_inflight.hpp"
#include "e4m/bus_stats.hpp"

using e4m::bus::Inflight;

void test_inflight_starts_empty() {
  const Inflight f;
  TEST_ASSERT_EQUAL_UINT32(0, f.events());
  TEST_ASSERT_EQUAL_UINT32(0, f.bytes());
  TEST_ASSERT_EQUAL_UINT32(0, f.peak_events());
  TEST_ASSERT_EQUAL_UINT32(0, f.peak_bytes());
}

void test_inflight_enter_counts_events_and_bytes() {
  Inflight f;
  f.enter(17);
  f.enter(0);
  TEST_ASSERT_EQUAL_UINT32(2, f.events());
  TEST_ASSERT_EQUAL_UINT32(17, f.bytes());
  TEST_ASSERT_EQUAL_UINT32(2, f.peak_events());
  TEST_ASSERT_EQUAL_UINT32(17, f.peak_bytes());
}

void test_inflight_leave_lowers_the_level_but_not_the_peak() {
  Inflight f;
  f.enter(10);
  f.enter(20);
  f.enter(30);
  f.leave(10);
  f.leave(20);
  TEST_ASSERT_EQUAL_UINT32(1, f.events());
  TEST_ASSERT_EQUAL_UINT32(30, f.bytes());
  TEST_ASSERT_EQUAL_UINT32(3, f.peak_events());
  TEST_ASSERT_EQUAL_UINT32(60, f.peak_bytes());
}

void test_inflight_peak_follows_a_later_higher_level() {
  Inflight f;
  f.enter(5);
  f.leave(5);
  for (int i = 0; i < 4; ++i) f.enter(8);
  TEST_ASSERT_EQUAL_UINT32(4, f.peak_events());
  TEST_ASSERT_EQUAL_UINT32(32, f.peak_bytes());
  for (int i = 0; i < 4; ++i) f.leave(8);
  f.enter(1);
  TEST_ASSERT_EQUAL_UINT32(4, f.peak_events());
  TEST_ASSERT_EQUAL_UINT32(32, f.peak_bytes());
}

void test_inflight_a_failed_post_is_taken_back() {
  Inflight f;
  f.enter(40);
  f.leave(40);
  TEST_ASSERT_EQUAL_UINT32(0, f.events());
  TEST_ASSERT_EQUAL_UINT32(0, f.bytes());
  TEST_ASSERT_EQUAL_UINT32(1, f.peak_events());
}

// A stray leave (an event that was never counted) must not wrap around.
void test_inflight_leave_never_goes_below_zero() {
  Inflight f;
  f.leave(12);
  TEST_ASSERT_EQUAL_UINT32(0, f.events());
  TEST_ASSERT_EQUAL_UINT32(0, f.bytes());
  f.enter(4);
  f.leave(100);
  TEST_ASSERT_EQUAL_UINT32(0, f.events());
  TEST_ASSERT_EQUAL_UINT32(0, f.bytes());
  TEST_ASSERT_EQUAL_UINT32(1, f.peak_events());
  TEST_ASSERT_EQUAL_UINT32(4, f.peak_bytes());
}

void test_inflight_payload_bytes_are_independent_of_event_count() {
  Inflight f;
  f.enter(0);
  f.enter(0);
  f.enter(0);
  TEST_ASSERT_EQUAL_UINT32(3, f.peak_events());
  TEST_ASSERT_EQUAL_UINT32(0, f.peak_bytes());
}

void test_stats_new_fields_default_to_zero() {
  const e4m::bus::Stats s;
  TEST_ASSERT_EQUAL_UINT32(0, s.queue_peak);
  TEST_ASSERT_EQUAL_UINT32(0, s.payload_peak_bytes);
  TEST_ASSERT_EQUAL_UINT32(0, s.coalesced);
}
