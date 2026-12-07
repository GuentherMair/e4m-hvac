#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "driver/i2c_master.h"
#include "e4m/sensors/ports.hpp"

namespace e4m::sensors {

// II2c over the IDF 5.5 master driver: port 0, board SDA/SCL, 400 kHz. One
// device handle per address, created on first use. Sensors task only.
class I2cBus final : public II2c {
 public:
  bool open();

  I2cStatus write(uint8_t addr, const uint8_t* data, size_t len) override;
  I2cStatus read(uint8_t addr, uint8_t* buf, size_t len) override;
  I2cStatus write_read(uint8_t addr, const uint8_t* wdata, size_t wlen,
                       uint8_t* rbuf, size_t rlen) override;

 private:
  struct Slot {
    uint8_t addr = 0;
    i2c_master_dev_handle_t dev = nullptr;
  };

  i2c_master_dev_handle_t device(uint8_t addr);
  I2cStatus finish(esp_err_t err, uint8_t addr);

  i2c_master_bus_handle_t bus_ = nullptr;
  std::array<Slot, 4> slots_{};
  uint32_t fail_streak_ = 0;
};

}  // namespace e4m::sensors
