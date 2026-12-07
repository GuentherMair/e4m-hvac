#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/events.hpp"
#include "e4m/types.hpp"

namespace e4m::hvac {

// Non-blocking serial port, 8E1. The glue wakes the machine on rx data.
class IUart {
 public:
  virtual ~IUart() = default;
  // Bytes accepted; must not block.
  virtual size_t write(const uint8_t* data, size_t n) = 0;
  // Bytes copied; 0 when nothing is waiting.
  virtual size_t read(uint8_t* out, size_t cap) = 0;
  // (Re)opens the port at `baud` and drops pending input.
  virtual void set_baud(uint32_t baud) = 0;
  virtual void flush_rx() = 0;
};

// Outputs of the machine; the glue turns each call into its HVAC_* event.
// Called from inside Hvac methods: implementations must not call back.
class IHvacSink {
 public:
  virtual ~IHvacSink() = default;
  virtual void link(bool connected) = 0;
  virtual void settings(const HvacSettings& settings) = 0;
  virtual void status(const HvacStatus& status) = 0;
  virtual void cmd_result(const HvacCmdResult& result) = 0;
  virtual void packet(const HvacPacket& packet) = 0;
  // The unit reported the 0.5 C encoding (sticky). Called once, right before
  // the settings() that announces it, so a reader woken by that event sees it.
  virtual void extended_temp(bool on) { (void)on; }
};

}  // namespace e4m::hvac
