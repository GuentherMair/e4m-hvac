#include <unity.h>

#include "e4m/hvac/hvac.hpp"
#include "suites.hpp"

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_fake_unit_tests();
  run_validate_tests();
  run_link_tests();
  run_poll_tests();
  run_command_tests();
  run_state_tests();
  run_remote_tests();
  run_soak_tests();
  run_wrap_republish_tests();
  return UNITY_END();
}
