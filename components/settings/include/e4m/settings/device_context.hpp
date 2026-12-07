#pragma once

#include <array>
#include <cstdint>

namespace e4m::settings {

// Facts about this device that some defaults depend on.
struct DeviceContext {
  std::array<uint8_t, 6> mac{};
};

}  // namespace e4m::settings
