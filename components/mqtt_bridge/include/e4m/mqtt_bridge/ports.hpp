#pragma once

#include "e4m/mqtt_link/bridge_core.hpp"
#include "e4m/product_events.hpp"

namespace e4m::mqtt_bridge {

using namespace mqtt_link;

// Where accepted commands go. Glue posts them on the bus.
class ICommandSink {
 public:
  virtual ~ICommandSink() = default;
  virtual void submit_hvac(const HvacSetCmd& cmd) = 0;
  virtual void submit_remote_temp(const RemoteTempCmd& cmd) = 0;
  virtual void submit_outdoor_temp(const OutdoorTempCmd& cmd) = 0;
};

}  // namespace e4m::mqtt_bridge
