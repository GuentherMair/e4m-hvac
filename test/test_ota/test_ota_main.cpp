// PlatformIO links every file of this directory into ONE binary, so the
// topic files expose run_*_tests() and only this file has main().
#include <unity.h>

#include "e4m/ota/confirm_policy.hpp"
#include "e4m/ota/image_header.hpp"
#include "e4m/ota/upload_session.hpp"
#include "e4m/ports.hpp"

void run_header_check_tests();
void run_upload_session_tests();
void run_confirm_policy_tests();

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_header_check_tests();
  run_upload_session_tests();
  run_confirm_policy_tests();
  return UNITY_END();
}
