#include <unity.h>

#include "e4m/cn105/frame.hpp"
#include "suites.hpp"

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  run_vector_tests();
  run_map_tests();
  run_encode_tests();
  run_reply_tests();
  run_decoder_tests();
  return UNITY_END();
}
