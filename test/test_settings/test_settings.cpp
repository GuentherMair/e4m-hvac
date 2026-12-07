#include <unity.h>

#include "e4m/settings/settings.hpp"
#include "e4m/types.hpp"

void setUp() {}
void tearDown() {}

void run_blob_tests();
void run_rules_tests();
void run_engine_tests();
void run_groups_tests();
void run_facade_tests();
void run_robust_tests();
void run_noop_tests();
void run_volatile_store_tests();

int main() {
  UNITY_BEGIN();
  run_blob_tests();
  run_rules_tests();
  run_engine_tests();
  run_groups_tests();
  run_facade_tests();
  run_robust_tests();
  run_noop_tests();
  run_volatile_store_tests();
  return UNITY_END();
}
