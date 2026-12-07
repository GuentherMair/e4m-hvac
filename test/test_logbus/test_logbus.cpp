#include <unity.h>

#include "e4m/logbus/bus.hpp"
#include "e4m/logbus/redact.hpp"
#include "e4m/logbus/ring.hpp"

void run_ring_tests();
void run_redact_tests();
void run_bus_tests();

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_ring_tests();
  run_redact_tests();
  run_bus_tests();
  return UNITY_END();
}
