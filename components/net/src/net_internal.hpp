#pragma once

#include <cstddef>
#include <cstdint>

namespace e4m::net::detail {

// Not optimised away, unlike a memset before a dead store.
inline void secure_zero(void* p, size_t n) {
  volatile uint8_t* v = static_cast<volatile uint8_t*>(p);
  for (size_t i = 0; i < n; ++i) v[i] = 0;
}

// Messages dropped by callbacks that must not log (tiT, sys_evt, app loop);
// the actor reports them from its own task.
uint32_t take_wifi_drops();

// A planned restart will stop the driver: its failures then are expected.
void wifi_restart_planned(bool planned);

enum class MsgKind : uint8_t {
  StaStarted,    // WIFI_EVENT_STA_START
  StaConnected,  // associated
  GotIp,         // a = ip4 (network order)
  LostIp,
  Disconnected,  // a = driver reason
  ScanDone,
  BtnSetup,
  ConfigChanged,  // a = ConfigGroup
  SetupSaved,
  ScanRequest,
};

// Everything the IDF callbacks and bus handlers tell the net actor.
struct Msg {
  MsgKind kind;
  uint32_t a = 0;
};

}  // namespace e4m::net::detail
