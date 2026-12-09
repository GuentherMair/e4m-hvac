#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/events.hpp"

namespace e4m::mqtt_bridge {

// ---- Generic engine ports -------------------------------------------------

// Never blocks: the glue queues. false = not accepted (queue full, link
// down); the bridge keeps the latest value and retries on the next tick().
// Topic and payload views are valid only during the call: copy them.
class ITransport {
 public:
  virtual ~ITransport() = default;
  virtual bool publish(std::string_view topic, std::string_view payload,
                       uint8_t qos, bool retain) = 0;
  virtual bool subscribe(std::string_view topic, uint8_t qos) = 0;
};

// ---- Product ports --------------------------------------------------------

// Where accepted commands go. Glue posts them as CMD_* / SYS_REBOOT_REQ.
class ICommandSink {
 public:
  virtual ~ICommandSink() = default;
  virtual void submit_hvac(const HvacSetCmd& cmd) = 0;
  virtual void submit_remote_temp(const RemoteTempCmd& cmd) = 0;
  virtual void submit_outdoor_temp(const OutdoorTempCmd& cmd) = 0;
  virtual void request_reboot() = 0;
  // nullopt = leave that switch unchanged. Runtime only, never persisted.
  virtual void set_debug(std::optional<bool> mqtt_log,
                         std::optional<bool> packets) = 0;
};

struct SysInfo {
  uint32_t heap_free = 0;
  std::string_view reset;  // reset reason token, e.g. "power_on"
};

// Read when sys/state is built; uptime comes from the tick clock.
class ISysInfo {
 public:
  virtual ~ISysInfo() = default;
  virtual SysInfo read() const = 0;
};

}  // namespace e4m::mqtt_bridge
