#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/net/start.hpp"
#include "e4m/settings/settings.hpp"

// Glue entry point of mqtt_bridge: esp-mqtt behind ITransport.
// Owner of the Bridge: the `mqtt_br` task. esp-mqtt's own task only forwards
// link and message events to it through a queue; bus handlers do the same,
// so nothing blocks the app loop and the Bridge needs no lock.
namespace e4m::mqtt_bridge {

// Called on the bridge task when sys/set changes a debug switch (runtime
// only). The firmware fans it out: hvac packet stream, logbus level, the
// REST debug state. nullopt = that switch is unchanged.
struct DebugHook {
  void* ctx = nullptr;
  void (*apply)(void* ctx, std::optional<bool> mqtt_log,
                std::optional<bool> packets) = nullptr;
};

struct Deps {
  const settings::Settings* settings = nullptr;  // read under `guard`
  net::SettingsGuard guard;
  DebugHook debug;
};

// Needs the app event bus (bus::init is called here). Subscribes to HVAC_*,
// SENSOR_*, NET_*, SYS_TIME_SYNCED and SYS_CONFIG_CHANGED; posts
// CMD_HVAC_SET, CMD_REMOTE_TEMP, SYS_REBOOT_REQ and MQTT_LINK. The client
// runs only while STA is up and `mqtt.host` is set. False on failure.
bool start(const Deps& deps);

// REST changed the debug switches: mirror them into the Bridge. Any task.
void set_debug_flags(bool mqtt_log, bool packets);

// For a logbus sink: queues one line for `B/debug/log`. Any task, never
// blocks, a no-op unless debug.mqtt_log is on (check first to skip work).
bool debug_log_enabled();
void debug_log_line(std::string_view line);

}  // namespace e4m::mqtt_bridge
