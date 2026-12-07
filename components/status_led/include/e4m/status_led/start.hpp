#pragma once

#include "e4m/status_led/state.hpp"

namespace e4m::status_led {

struct Deps {
  bool led_enabled = true;    // unit.led_enabled
  bool wifi_expected = true;  // an SSID is configured
  bool mqtt_expected = false;  // an MQTT host is configured
};

// Drives the single WS2812 (GPIO35, RMT). Derives states from bus events;
// see the mapping at the top of src/status_led_idf.cpp. Subscribe before
// the events of interest are posted, so start it early. Idempotent.
bool start(const Deps& deps);

// Thread-safe. unit.led_enabled changed. Safety states (OTA, reset armed)
// still show while disabled.
void set_enabled(bool enabled);

// Thread-safe. The configuration changed what "everything up" requires.
void set_expected(bool wifi, bool mqtt);

// Thread-safe. A latched fault (safe mode, bus headroom): shows Error
// unless OTA, reset, setup or Wi-Fi connecting outrank it, and hides AllUp.
void set_fault(bool on);

// Thread-safe. States owned by the caller (for example a latched Error);
// they are OR-ed with the derived ones.
void set_states(StateSet states);

}  // namespace e4m::status_led
