#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/types.hpp"

namespace e4m::ota {

// Writes one image into the inactive slot. Glue wraps esp_ota_*.
class IOtaWriter {
 public:
  virtual ~IOtaWriter() = default;
  // Opens the inactive slot for `total_size` bytes.
  virtual bool begin(size_t total_size) = 0;
  virtual bool write(const uint8_t* data, size_t len) = 0;
  // Verifies the image and selects it for the next boot.
  virtual bool end() = 0;
  // Idempotent and legal in any state (also after a failed begin/end).
  // Must leave the boot partition untouched.
  virtual void abort() = 0;
  virtual size_t slot_size() const = 0;
};

// Receives every state change; glue publishes SYS_OTA_STATE.
class IOtaStateSink {
 public:
  virtual ~IOtaStateSink() = default;
  virtual void on_ota_state(OtaState state, uint8_t percent) = 0;
};

}  // namespace e4m::ota
