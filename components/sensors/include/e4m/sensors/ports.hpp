#pragma once

#include <cstddef>
#include <cstdint>

namespace e4m::sensors {

// Short: fewer bytes than requested arrived (glue maps partial transfers).
enum class I2cStatus : uint8_t { Ok, Nack, Timeout, Error, Short };

// 7-bit addresses. Every call is one bus transaction and may block briefly.
class II2c {
 public:
  virtual ~II2c() = default;
  virtual I2cStatus write(uint8_t addr, const uint8_t* data, size_t len) = 0;
  virtual I2cStatus read(uint8_t addr, uint8_t* buf, size_t len) = 0;
  virtual I2cStatus write_read(uint8_t addr, const uint8_t* wdata, size_t wlen,
                               uint8_t* rbuf, size_t rlen) = 0;
};

}  // namespace e4m::sensors
