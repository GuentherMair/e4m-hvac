#pragma once

#include <cstdint>
#include <string_view>

#include "e4m/types.hpp"

namespace e4m::net {

// Wi-Fi driver commands. All are non-blocking; outcomes come back as
// inputs of NetStateMachine (on_got_ip, on_sta_disconnected, ...).
class IWifi {
 public:
  virtual ~IWifi() = default;
  // Begins ONE connection attempt (configure + connect).
  virtual void start_sta(std::string_view ssid, std::string_view psk) = 0;
  // Cancels a pending attempt or drops the link.
  virtual void stop_sta() = 0;
  // channel 0 = automatic.
  virtual void start_ap(std::string_view ssid, std::string_view psk,
                        uint8_t channel) = 0;
  virtual void stop_ap() = 0;
  virtual void start_scan() = 0;
};

// Outputs of the state machine; the glue turns them into NET_* / SYS_*
// events. ap_up()/ap_down() are emitted right after the matching command.
class INetSink {
 public:
  virtual ~INetSink() = default;
  virtual void sta_up(uint32_t ip4, int8_t rssi) = 0;
  virtual void sta_down(NetDownReason reason) = 0;
  virtual void ap_up() = 0;
  virtual void ap_down() = 0;
  // expires_at_us: end of the setup window, 0 exactly when inactive.
  virtual void setup_mode(bool active, uint64_t expires_at_us) = 0;
};

class IRandom {
 public:
  virtual ~IRandom() = default;
  virtual uint32_t next() = 0;
};

}  // namespace e4m::net
