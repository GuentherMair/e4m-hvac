// PlatformIO links every file of this directory into ONE binary, so the
// topic files expose run_*_tests() and only this file has main().
#include <unity.h>

#include "e4m/ports.hpp"
#include "e4m/system/format.hpp"
#include "e4m/system/reboot.hpp"

void run_boot_guard_tests();
void run_factory_reset_tests();
void run_format_tests();
void run_lock_order_tests();
void run_periodic_tests();
void run_reboot_tests();

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_format_tests();
  run_reboot_tests();
  run_factory_reset_tests();
  run_lock_order_tests();
  run_boot_guard_tests();
  run_periodic_tests();
  return UNITY_END();
}
