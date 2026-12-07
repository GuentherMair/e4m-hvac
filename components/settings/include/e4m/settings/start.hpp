#pragma once

#include <cstdint>

#include "e4m/settings/ports.hpp"
#include "e4m/settings/settings.hpp"

namespace e4m::settings {

// Every settings group lives in this NVS namespace. A factory reset erases
// it, "e4m_bsec" and the Wi-Fi driver's "nvs.net80211". The driver itself
// never saves credentials (WIFI_STORAGE_RAM, no NVS config).
inline constexpr const char* kNvsNamespace = "e4m";

enum class StartMode : uint8_t {
  Persistent,
  // Safe mode: every group starts at its defaults except the admin record
  // (a crash loop must not reopen the setup); changes live in RAM only and
  // NVS is never written (factory_reset() still erases it).
  VolatileDefaults,
};

// Initialises NVS (erasing it when full or from a newer IDF), loads every
// group and logs the outcome per group, never values. Returns the shared
// facade for the program lifetime, nullptr on failure. Idempotent.
Settings* start(StartMode mode = StartMode::Persistent);

// nullptr before a successful start().
Settings* instance();

// Settings is single-owner: hold the lock around every call on it from any
// task, and copy values out before releasing. Not recursive. The change
// sink posts SysEvent::ConfigChanged while the lock is held; with a full
// event queue that waits up to bus::kCriticalWaitMs (100 ms), except on the
// app loop task where it never waits. Lock order: api -> settings -> system.
void lock();
void unlock();

class Guard {
 public:
  Guard() { lock(); }
  ~Guard() { unlock(); }
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;
};

// Raw store over the same namespace for other persistent state; thread-safe
// by itself. nullptr before start().
IStore* store();

// Under the lock: erases the namespace and returns the facade to defaults.
// False if not started or the erase failed. The caller reboots.
bool factory_reset();

}  // namespace e4m::settings
