#pragma once

#include "e4m/status_led/state.hpp"

namespace e4m::status_led {

// What the glue learns from bus events and configuration.
struct Inputs {
  bool wifi_expected = true;    // an SSID is configured
  bool mqtt_expected = false;   // an MQTT host is configured
  bool sta_up = false;
  bool auth_failed = false;     // last disconnect was an authentication failure
  bool hvac_up = false;
  bool mqtt_up = false;
  bool setup = false;
  bool ota = false;
  bool reset_armed = false;
  bool fault = false;           // latched: failed factory reset, safe mode
  StateSet external;            // owned by the caller, OR-ed in
};

// Which states hold now; the table priority picks the one that shows.
StateSet derive_states(const Inputs& in);

}  // namespace e4m::status_led
