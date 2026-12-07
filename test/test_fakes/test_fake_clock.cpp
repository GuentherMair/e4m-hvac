#include <unity.h>

// LDF does not follow includes inside test/fakes: name the component here.
#include "e4m/ports.hpp"
#include "fake_clock.hpp"

void setUp() {}
void tearDown() {}

void test_clock_advances_only_when_told() {
  e4m::fakes::FakeClock fake;
  const e4m::IClock& clock = fake;

  TEST_ASSERT_EQUAL_UINT64(0, clock.now_us());
  fake.advance_us(1500);
  TEST_ASSERT_EQUAL_UINT64(1500, clock.now_us());
  TEST_ASSERT_EQUAL_UINT64(1500, clock.now_us());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_clock_advances_only_when_told);
  return UNITY_END();
}
