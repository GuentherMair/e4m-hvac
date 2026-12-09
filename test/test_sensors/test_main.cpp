#include <unity.h>

#include "e4m/sensors/derived.hpp"
#include "suites.hpp"

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_derived_tests();
  run_demand_tests();
  run_demand_outdoor_tests();
  run_fake_i2c_tests();
  run_sht40_tests();
  run_bmp280_tests();
  run_env4_tests();
  run_bme688_tests();
  run_scheduler_tests();
  return UNITY_END();
}
