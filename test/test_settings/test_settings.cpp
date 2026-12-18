#include <unity.h>

#include "e4m/settings/settings.hpp"
#include "e4m/product_events.hpp"

void setUp() {}
void tearDown() {}

void run_groups_tests();
void run_robust_tests();

int main() {
  UNITY_BEGIN();
  run_groups_tests();
  run_robust_tests();
  return UNITY_END();
}
