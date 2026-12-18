#pragma once

#include <string_view>

#include "e4m/mqtt_link/bridge_task.hpp"

// Glue entry point of mqtt_bridge: heat pump and sensors on MQTT.
namespace e4m::mqtt_bridge {

// Needs the app event bus. Posts CMD_HVAC_SET, CMD_REMOTE_TEMP,
// CMD_OUTDOOR_TEMP, SYS_REBOOT_REQ and MQTT_LINK. False on failure.
bool start(const mqtt_link::Deps& deps);

// REST changed the debug switches: mirror them into the bridge. Any task.
void set_debug_flags(bool mqtt_log, bool packets);

// For a logbus sink: queues one line for `B/debug/log`. Any task, never
// blocks, a no-op unless debug.mqtt_log is on (check first to skip work).
bool debug_log_enabled();
void debug_log_line(std::string_view line);

}  // namespace e4m::mqtt_bridge
