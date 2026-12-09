// PlatformIO links every file of this directory into ONE binary, so the
// topic files expose run_*_tests() and only this file has main().
#include <unity.h>

#include "e4m/json/json.hpp"

void run_writer_tests();
void run_valid_tests();
void run_invalid_tests();
void run_limit_tests();
void run_accessor_tests();
void run_number_tests();
void run_property_tests();
void run_path_tests();

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_writer_tests();
  run_valid_tests();
  run_invalid_tests();
  run_limit_tests();
  run_accessor_tests();
  run_number_tests();
  run_property_tests();
  run_path_tests();
  return UNITY_END();
}
