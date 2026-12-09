#include <unity.h>

#include "e4m/json/json.hpp"
#include "e4m/sensors/derived.hpp"
#include "e4m/tokens.hpp"
#include "mqtt_suites.hpp"

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_topic_tests();
  run_command_tests();
  run_payload_tests();
  run_discovery_tests();
  run_incoming_tests();
  run_state_tests();
  run_env_tests();
  run_lifecycle_tests();
  run_fuzz_tests();
  run_outdoor_tests();
  return UNITY_END();
}
