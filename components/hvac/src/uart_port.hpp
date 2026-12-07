#pragma once

#include <cstddef>
#include <cstdint>

#include "driver/uart.h"
#include "e4m/hvac/ports.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

namespace e4m::hvac {

// IUart over the IDF UART driver. Used from the hvac task only, except
// open() which runs once from start().
class UartPort final : public IUart {
 public:
  static constexpr uart_port_t kPort = UART_NUM_1;

  // Installs the driver at 2400 8E1 on the board pins; `events` receives the
  // driver's event queue.
  bool open(QueueHandle_t* events);

  size_t write(const uint8_t* data, size_t n) override;
  size_t read(uint8_t* out, size_t cap) override;
  void set_baud(uint32_t baud) override;
  void flush_rx() override;
};

}  // namespace e4m::hvac
