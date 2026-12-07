#include <unity.h>

#include "e4m/bus.hpp"

void test_bus_header_compiles_and_maps_bases() {
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(e4m::bus::Base::Hvac),
                          static_cast<uint8_t>(
                              e4m::bus::base_of<e4m::HvacEvent>()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(e4m::bus::Base::Ui),
                          static_cast<uint8_t>(
                              e4m::bus::base_of<e4m::UiEvent>()));
}
