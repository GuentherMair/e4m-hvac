#pragma once

#include <cstdint>

#include "e4m/types.hpp"

namespace e4m::net {

// wifi_err_reason_t of the driver, as numbers (no IDF header here).
constexpr uint16_t kReasonAssocLeave = 8;  // we called esp_wifi_disconnect()

// `was_up`: the link had an IP when it dropped.
NetDownReason map_disconnect_reason(uint16_t reason, bool was_up);

// Disconnect caused by our own stop_sta(); the glue drops it once.
inline bool is_local_leave(uint16_t reason) {
  return reason == kReasonAssocLeave;
}

// A planned restart stops the Wi-Fi driver under the net actor; calls that
// then fail because the driver is stopped are expected, not faults.
enum class DriverFailureLevel : uint8_t { Warn, Error };
constexpr DriverFailureLevel driver_failure_level(bool restart_planned,
                                                  bool driver_stopped) {
  return restart_planned && driver_stopped ? DriverFailureLevel::Warn
                                           : DriverFailureLevel::Error;
}

}  // namespace e4m::net
