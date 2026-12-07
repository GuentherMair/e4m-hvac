#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/net/ports.hpp"
#include "e4m/net/scan.hpp"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

namespace e4m::net::detail {

// IWifi over esp_wifi + esp_netif. Every method runs on the net actor; the
// IDF event handlers only post Msg items to `queue`.
class EspWifi final : public IWifi {
 public:
  // Netifs, Wi-Fi init, SoftAP address and DHCP; does not start the radio.
  bool init(QueueHandle_t queue);

  void start_sta(std::string_view ssid, std::string_view psk) override;
  void stop_sta() override;
  void start_ap(std::string_view ssid, std::string_view psk,
                uint8_t channel) override;
  void stop_ap() override;
  void start_scan() override;

  void set_hostname(const char* name);
  // The actor saw STA_START: run what waited for the interface.
  void on_sta_started();
  void on_sta_stopped() { sta_ready_ = false; }
  // True for the disconnect caused by our own stop_sta(); consumes it.
  bool consume_local_leave(uint16_t reason, uint64_t now_us);
  void on_sta_disconnected() { sta_active_ = false; }

  int8_t rssi() const;
  bool scan_running() const { return scanning_; }
  void clear_scan_running() { scanning_ = false; }
  // Reads and frees the driver's scan list.
  size_t collect_scan(RawScanEntry* out, size_t cap);
  // A SCAN_DONE nobody asked for (the driver's own connect scans).
  void discard_scan();

 private:
  enum : uint8_t { kModeSta = 1, kModeAp = 2 };
  // Mode before config before start: the AP must never run unconfigured.
  bool set_mode(uint8_t want);
  bool ensure_started();
  void apply_hostname();
  void connect_now();
  void issue_scan();
  void leave_sta(uint64_t now_us);

  esp_netif_t* sta_netif_ = nullptr;
  esp_netif_t* ap_netif_ = nullptr;
  bool initialised_ = false;
  bool started_ = false;
  uint8_t mode_ = 0;
  bool sta_ready_ = false;   // STA_START seen for the current mode
  bool want_connect_ = false;
  bool sta_active_ = false;  // a connect was issued and not yet torn down
  bool scan_pending_ = false;
  bool scanning_ = false;
  uint64_t leave_expected_until_us_ = 0;
  char hostname_[33] = {};
};

}  // namespace e4m::net::detail
