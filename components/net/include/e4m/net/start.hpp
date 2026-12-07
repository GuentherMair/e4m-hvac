#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/net/scan.hpp"
#include "e4m/settings/settings.hpp"

// Glue entry point of the net component (ESP-IDF Wi-Fi, captive DNS, mDNS,
// SNTP). Owner of the NetStateMachine: the `net` actor task. Everything else
// talks to it through events or through INetControl (never blocks).
namespace e4m::net {

// Lock around the shared settings::Settings object. Readers (net, mqtt) take
// it for a copy; the api glue holds it while a request runs. Empty = no lock.
struct SettingsGuard {
  void* ctx = nullptr;
  void (*lock)(void* ctx) = nullptr;
  void (*unlock)(void* ctx) = nullptr;
};

// The guard over settings::lock()/unlock() (the one settings mutex, NOT
// recursive); every glue Deps (net, mqtt_bridge, api) should share it.
const SettingsGuard& default_settings_guard();

// What other glue (api) may ask of the net actor.
class INetControl {
 public:
  virtual ~INetControl() = default;
  // Lock free: setup mode is on and not expired (the router adds the AP check).
  virtual bool setup_active() const = 0;
  // Posts a scan request; false when the actor queue is full. The state
  // machine still refuses outside setup mode (the scan then never runs).
  virtual bool request_scan() = 0;
  virtual bool scan_running() const = 0;
  // The stored admin record exists but cannot be used (corrupt, newer
  // schema). Setup mode then opens only through the button. Lock free.
  virtual bool auth_fault() const = 0;
  // Last completed scan, raw driver entries.
  virtual size_t scan_results(RawScanEntry* out, size_t cap) = 0;
  // POST /api/setup stored the settings: apply them as a setup save (the AP
  // stays up 15 s after STA_UP). Never blocks.
  virtual void setup_saved() = 0;
};

struct Deps {
  // Read-only here; the api glue writes it. Must outlive the firmware.
  const settings::Settings* settings = nullptr;
  SettingsGuard guard;
};

// Creates the Wi-Fi stack, the actor and the services, then boots the state
// machine from the settings. Needs app_events (bus::init is called here).
// Posts NET_*, SYS_SETUP_MODE, SYS_TIME_SYNCED; listens to UI_BTN_SETUP and
// SYS_CONFIG_CHANGED(net, auth). Returns false on any setup failure.
// Call it LAST of the glue starts: the first events (AP up, setup mode) go
// out within milliseconds and subscribers registered later would miss them.
bool start(const Deps& deps);

// Usable before start() so api::start() can take it first; until then it
// refuses scans and reports no setup mode.
INetControl* control();

}  // namespace e4m::net
