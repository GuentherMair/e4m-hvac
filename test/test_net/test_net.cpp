#include <unity.h>

#include "e4m/net/ports.hpp"
#include "suites.hpp"

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_naming_tests();
  run_scan_tests();
  run_backoff_tests();
  run_captive_tests();
  run_state_tests();
  run_fuzz_tests();
  return UNITY_END();
}
