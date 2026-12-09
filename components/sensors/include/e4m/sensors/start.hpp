#pragma once

#include "e4m/sensors/derived.hpp"

namespace e4m::sensors {

// Fills `out` from the current `env` settings. Runs on the sensors task
// (never on the app event task). false = keep the values in force.
using EnvSettingsFn = bool (*)(void* ctx, EnvSettingsView* out);

struct Deps {
  EnvSettingsFn env = nullptr;  // null: the EnvSettingsView defaults
  void* ctx = nullptr;
};

// Owner task "sensors": the only context touching I2C, the sensor, the
// scheduler and (BSEC2) BSEC and its NVS state. Posts SENSOR_PRESENT/READING;
// follows CONFIG_CHANGED(Env, Net) and CMD_OUTDOOR_TEMP and reads the wall
// clock for the season; BOOT_DONE makes it say presence and the last
// reading again (late subscribers); with BSEC2 REBOOTING saves the state
// (not before a factory reset). Idempotent.
bool start(const Deps& deps);

}  // namespace e4m::sensors
