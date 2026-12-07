#include <unity.h>

#include "e4m/events.hpp"

void setUp() {}
void tearDown() {}

void test_payloads_fit_event_limit() {
  TEST_ASSERT_LESS_OR_EQUAL_UINT(e4m::kMaxEventPayload,
                                 sizeof(e4m::SensorReading));
  TEST_ASSERT_LESS_OR_EQUAL_UINT(e4m::kMaxEventPayload,
                                 sizeof(e4m::HvacSetCmd));
}

void test_bus_header_compiles_and_maps_bases();
void test_capacity_constants_keep_their_margin();
void test_headroom_table();
void test_headroom_defaults_to_the_real_capacity();
void test_stats_default_to_zero();

void test_empty_patch() {
  e4m::SettingsPatch p;
  TEST_ASSERT_TRUE(p.empty());
  p.fan = e4m::Fan::Quiet;
  TEST_ASSERT_FALSE(p.empty());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_payloads_fit_event_limit);
  RUN_TEST(test_empty_patch);
  RUN_TEST(test_bus_header_compiles_and_maps_bases);
  RUN_TEST(test_capacity_constants_keep_their_margin);
  RUN_TEST(test_headroom_table);
  RUN_TEST(test_headroom_defaults_to_the_real_capacity);
  RUN_TEST(test_stats_default_to_zero);
  return UNITY_END();
}
