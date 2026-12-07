#pragma once

#include "e4m/sensors/config.hpp"

#ifdef E4M_BSEC2

#include <cstddef>
#include <cstdint>

namespace e4m::sensors {

// BSEC2 state blob in its own NVS namespace, apart from the settings groups.
// Never erases the partition; without a usable one it simply stores nothing.
class BsecStateStore {
 public:
  // Bytes loaded (<= cap), 0 when nothing usable is stored.
  size_t load(uint8_t* buf, size_t cap);
  bool save(const uint8_t* buf, size_t len);
  void erase();
};

}  // namespace e4m::sensors

#endif
