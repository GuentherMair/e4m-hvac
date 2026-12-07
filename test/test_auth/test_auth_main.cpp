// PlatformIO links every file of this directory into ONE binary, so the
// topic files expose run_*_tests() and only this file has main().
#include <unity.h>

#include "e4m/auth/ports.hpp"

void run_crypto_vectors_tests();
void run_ct_tests();
void run_password_tests();
void run_session_tests();
void run_lockout_tests();
void run_authorize_tests();
void run_cookie_tests();

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_crypto_vectors_tests();
  run_ct_tests();
  run_password_tests();
  run_session_tests();
  run_lockout_tests();
  run_authorize_tests();
  run_cookie_tests();
  return UNITY_END();
}
