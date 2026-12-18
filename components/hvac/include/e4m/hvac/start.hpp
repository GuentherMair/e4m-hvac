#pragma once

#include <cstdint>

#include "e4m/product_events.hpp"

namespace e4m::hvac {

struct Config {
  Limits limits;
  uint32_t remote_timeout_s = 300;
};

// Fills `out` from the current `unit` settings. Runs on the hvac task (never
// on the app event task), so it may take the settings mutex. false = keep the
// values in force.
using ConfigFn = bool (*)(void* ctx, Config* out);

struct Deps {
  ConfigFn config = nullptr;  // null: the core's defaults stay
  void* ctx = nullptr;
};

// Owner task "hvac" (core 1): the only context touching the Hvac core and
// UART1 (8E1). Subscribes to CMD_HVAC_SET, CMD_REMOTE_TEMP, CONFIG_CHANGED
// (Unit) and BOOT_DONE (says link/settings/status again for late
// subscribers); posts HVAC_*. Idempotent; calls bus::init() itself.
bool start(const Deps& deps);

// Runtime-only `debug.packets` toggle; safe from any task.
void set_debug_packets(bool on);

// The unit reported the 0.5 C encoding (sticky since boot). Already true
// when the HVAC_SETTINGS event announcing it is delivered. Any task.
bool extended_temp();

}  // namespace e4m::hvac
