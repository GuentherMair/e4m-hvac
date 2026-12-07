// PlatformIO links every file of this directory into ONE binary, so the
// topic files expose run_*_tests() and only this file has main().
#include <unity.h>

#include "api_suites.hpp"
#include "e4m/api/api.hpp"
#include "e4m/auth/authorize.hpp"
#include "e4m/json/json.hpp"
#include "e4m/net/scan.hpp"
#include "e4m/ota/upload_session.hpp"
#include "e4m/ports.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/system/reboot.hpp"
#include "e4m/units/convert.hpp"

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_guard_tests();
  run_http_tests();
  run_lock_tests();
  run_json_util_tests();
  run_router_tests();
  run_matrix_tests();
  run_admission_tests();
  run_login_tests();
  run_hvac_tests();
  run_config_tests();
  run_setup_tests();
  run_system_tests();
  run_ota_tests();
  run_sse_tests();
  run_state_tests();
  run_hostile_tests();
  return UNITY_END();
}
