#include "wifi_driver.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>

#include "dhcpserver/dhcpserver.h"
#include "dns_server.hpp"
#include "e4m/net/captive.hpp"
#include "e4m/net/wifi_reason.hpp"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "net_internal.hpp"

namespace e4m::net::detail {
namespace {

const char* const kTag = "net_wifi";

// How long after our own esp_wifi_disconnect() a reason-8 event is ours.
constexpr uint64_t kLeaveWindowUs = 2'000'000;
constexpr uint8_t kApMaxStations = 2;
constexpr uint8_t kApDefaultChannel = 1;
constexpr size_t kScanCollectMax = 48;  // == api::IWifiScan::kRawMax

QueueHandle_t g_queue = nullptr;
std::atomic<uint32_t> g_drops{0};
std::atomic<bool> g_restart_planned{false};

// sys_evt and tiT callers have little stack: count, never log.
void post(MsgKind kind, uint32_t a = 0) {
  const Msg m{kind, a};
  if (xQueueSend(g_queue, &m, 0) != pdTRUE) g_drops.fetch_add(1);
}

// Runs on the default event loop task: translate and return.
void on_wifi_event(void*, esp_event_base_t, int32_t id, void* data) {
  switch (id) {
    case WIFI_EVENT_STA_START: post(MsgKind::StaStarted); break;
    case WIFI_EVENT_STA_CONNECTED: post(MsgKind::StaConnected); break;
    case WIFI_EVENT_STA_DISCONNECTED: {
      const auto* e = static_cast<const wifi_event_sta_disconnected_t*>(data);
      post(MsgKind::Disconnected, e->reason);
      break;
    }
    case WIFI_EVENT_SCAN_DONE: post(MsgKind::ScanDone); break;
    default: break;
  }
}

void on_ip_event(void*, esp_event_base_t, int32_t id, void* data) {
  if (id == IP_EVENT_STA_GOT_IP) {
    const auto* e = static_cast<const ip_event_got_ip_t*>(data);
    post(MsgKind::GotIp, e->ip_info.ip.addr);
  } else if (id == IP_EVENT_STA_LOST_IP) {
    post(MsgKind::LostIp);
  }
}

// Copies at most n bytes and zero-pads; the Wi-Fi structs are not NUL based.
void copy_padded(uint8_t* dst, size_t cap, std::string_view s) {
  std::memset(dst, 0, cap);
  std::memcpy(dst, s.data(), s.size() < cap ? s.size() : cap);
}

// Credentials must not linger on the stack.
void wipe(void* p, size_t n) {
  volatile uint8_t* v = static_cast<volatile uint8_t*>(p);
  for (size_t i = 0; i < n; ++i) v[i] = 0;
}

bool check(esp_err_t err, const char* what) {
  if (err == ESP_OK) return true;
  const bool stopped = err == ESP_ERR_WIFI_STOP_STATE ||
                       err == ESP_ERR_WIFI_NOT_STARTED;
  if (driver_failure_level(g_restart_planned.load(), stopped) ==
      DriverFailureLevel::Warn) {
    ESP_LOGW(kTag, "%s: %s (planned restart)", what, esp_err_to_name(err));
  } else {
    ESP_LOGE(kTag, "%s failed: %s", what, esp_err_to_name(err));
  }
  return false;
}

void configure_ap_network(esp_netif_t* ap) {
  esp_netif_ip_info_t ip = {};
  esp_netif_set_ip4_addr(&ip.ip, kApIp4[0], kApIp4[1], kApIp4[2], kApIp4[3]);
  esp_netif_set_ip4_addr(&ip.gw, kApIp4[0], kApIp4[1], kApIp4[2], kApIp4[3]);
  esp_netif_set_ip4_addr(&ip.netmask, 255, 255, 255, 0);

  // The DHCP server must be stopped while its address and options change.
  const esp_err_t stop = esp_netif_dhcps_stop(ap);
  if (stop != ESP_OK && stop != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
    check(stop, "dhcps_stop");
  }
  check(esp_netif_set_ip_info(ap, &ip), "ap set_ip_info");

  // Offer ourselves as the DNS server: the captive DNS answers every name.
  dhcps_offer_t offer = OFFER_DNS;
  check(esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET,
                               ESP_NETIF_DOMAIN_NAME_SERVER, &offer,
                               sizeof offer),
        "dhcps offer dns");
  esp_netif_dns_info_t dns = {};
  dns.ip.type = ESP_IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4 = ip.ip;
  check(esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, &dns), "ap dns");
  check(esp_netif_dhcps_start(ap), "dhcps_start");
}

}  // namespace

uint32_t take_wifi_drops() { return g_drops.exchange(0); }

void wifi_restart_planned(bool planned) { g_restart_planned.store(planned); }

bool EspWifi::init(QueueHandle_t queue) {
  if (initialised_) return true;
  g_queue = queue;

  if (!check(esp_netif_init(), "netif_init")) return false;
  const esp_err_t loop = esp_event_loop_create_default();
  if (loop != ESP_OK && loop != ESP_ERR_INVALID_STATE) {
    return check(loop, "event_loop_create_default");
  }
  sta_netif_ = esp_netif_create_default_wifi_sta();
  ap_netif_ = esp_netif_create_default_wifi_ap();
  if (sta_netif_ == nullptr || ap_netif_ == nullptr) {
    ESP_LOGE(kTag, "netif creation failed");
    return false;
  }

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (!check(esp_wifi_init(&cfg), "wifi_init")) return false;
  // Credentials live in our settings, never in the driver's NVS copy.
  if (!check(esp_wifi_set_storage(WIFI_STORAGE_RAM), "set_storage")) {
    return false;
  }
#ifdef E4M_WIFI_PS_NONE
  check(esp_wifi_set_ps(WIFI_PS_NONE), "set_ps");
#else
  check(esp_wifi_set_ps(WIFI_PS_MIN_MODEM), "set_ps");
#endif
  if (!check(esp_event_handler_instance_register(
                 WIFI_EVENT, ESP_EVENT_ANY_ID, &on_wifi_event, nullptr,
                 nullptr),
             "register wifi events") ||
      !check(esp_event_handler_instance_register(
                 IP_EVENT, IP_EVENT_STA_GOT_IP, &on_ip_event, nullptr, nullptr),
             "register got_ip") ||
      !check(esp_event_handler_instance_register(
                 IP_EVENT, IP_EVENT_STA_LOST_IP, &on_ip_event, nullptr,
                 nullptr),
             "register lost_ip")) {
    return false;
  }
  configure_ap_network(ap_netif_);
  if (!dns_task_start()) {
    ESP_LOGE(kTag, "dns task not started");
    return false;
  }
  initialised_ = true;
  return true;
}

bool EspWifi::set_mode(uint8_t want) {
  if (want == mode_ && (started_ || want == 0)) return true;
  wifi_mode_t m = WIFI_MODE_NULL;
  if (want == (kModeSta | kModeAp)) {
    m = WIFI_MODE_APSTA;
  } else if (want == kModeSta) {
    m = WIFI_MODE_STA;
  } else if (want == kModeAp) {
    m = WIFI_MODE_AP;
  }
  if (!check(esp_wifi_set_mode(m), "set_mode")) return false;
  if ((want & kModeSta) == 0 || (mode_ & kModeSta) == 0) sta_ready_ = false;
  mode_ = want;
  return true;
}

bool EspWifi::ensure_started() {
  if (started_) return true;
  if (!check(esp_wifi_start(), "wifi_start")) return false;
  started_ = true;
  return true;
}

void EspWifi::set_hostname(const char* name) {
  std::strncpy(hostname_, name, sizeof hostname_ - 1);
  hostname_[sizeof hostname_ - 1] = '\0';
  apply_hostname();
}

void EspWifi::apply_hostname() {
  if (sta_netif_ == nullptr || hostname_[0] == '\0') return;
  const esp_err_t err = esp_netif_set_hostname(sta_netif_, hostname_);
  // Not ready until STA_START: on_sta_started() applies it again.
  if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_IF_NOT_READY) {
    check(err, "set_hostname");
  }
}

void EspWifi::start_sta(std::string_view ssid, std::string_view psk) {
  wifi_config_t cfg = {};
  copy_padded(cfg.sta.ssid, sizeof cfg.sta.ssid, ssid);
  copy_padded(cfg.sta.password, sizeof cfg.sta.password, psk);
  cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  // A secured network must never be joined as an open lookalike.
  cfg.sta.threshold.authmode =
      psk.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
  cfg.sta.pmf_cfg.capable = true;
  cfg.sta.pmf_cfg.required = false;
  cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

  const bool ok = set_mode(mode_ | kModeSta) &&
                  check(esp_wifi_set_config(WIFI_IF_STA, &cfg), "sta config") &&
                  ensure_started();
  wipe(&cfg, sizeof cfg);
  if (!ok) return;

  want_connect_ = true;
  if (sta_ready_) {
    apply_hostname();
    connect_now();
  }  // else: on_sta_started() connects when the interface is up
}

void EspWifi::connect_now() {
  if (sta_active_) leave_sta(esp_timer_get_time());
  const esp_err_t err = esp_wifi_connect();
  if (err == ESP_OK) {
    sta_active_ = true;
  } else {
    // The state machine's connect deadline turns this into a failed attempt.
    ESP_LOGW(kTag, "wifi_connect: %s", esp_err_to_name(err));
  }
}

void EspWifi::leave_sta(uint64_t now_us) {
  if (esp_wifi_disconnect() == ESP_OK) {
    leave_expected_until_us_ = now_us + kLeaveWindowUs;
  }
  sta_active_ = false;
}

void EspWifi::stop_sta() {
  want_connect_ = false;
  if (sta_active_) leave_sta(esp_timer_get_time());
}

void EspWifi::on_sta_started() {
  sta_ready_ = true;
  apply_hostname();  // the netif exists now; DHCP starts after the connect
  if (want_connect_) connect_now();
  if (scan_pending_) {
    scan_pending_ = false;
    issue_scan();
  }
}

bool EspWifi::consume_local_leave(uint16_t reason, uint64_t now_us) {
  if (leave_expected_until_us_ == 0) return false;
  if (now_us >= leave_expected_until_us_) {
    leave_expected_until_us_ = 0;
    return false;
  }
  if (!is_local_leave(reason)) return false;
  leave_expected_until_us_ = 0;
  return true;
}

void EspWifi::start_ap(std::string_view ssid, std::string_view psk,
                       uint8_t channel) {
  wifi_config_t cfg = {};
  copy_padded(cfg.ap.ssid, sizeof cfg.ap.ssid, ssid);
  cfg.ap.ssid_len = static_cast<uint8_t>(ssid.size());
  copy_padded(cfg.ap.password, sizeof cfg.ap.password, psk);
  cfg.ap.channel = channel != 0 ? channel : kApDefaultChannel;
  cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
  cfg.ap.max_connection = kApMaxStations;
  cfg.ap.beacon_interval = 100;
  cfg.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
  cfg.ap.pmf_cfg.required = false;

  const uint8_t used_channel = cfg.ap.channel;
  const bool ok = set_mode(mode_ | kModeAp) &&
                  check(esp_wifi_set_config(WIFI_IF_AP, &cfg), "ap config") &&
                  ensure_started();
  wipe(&cfg, sizeof cfg);
  if (ok) {
    // The SSID is broadcast anyway; never log the password.
    ESP_LOGI(kTag, "AP '%.*s' on channel %u", static_cast<int>(ssid.size()),
             ssid.data(), static_cast<unsigned>(used_channel));
    dns_enable();
  }
}

void EspWifi::stop_ap() {
  dns_disable();
  set_mode(mode_ & ~kModeAp);
}

void EspWifi::start_scan() {
  if (scanning_) return;
  scanning_ = true;
  // A scan needs the STA interface, also while only the AP was running.
  if (!set_mode(mode_ | kModeSta) || !ensure_started()) {
    scanning_ = false;
    return;
  }
  if (sta_ready_) {
    issue_scan();
  } else {
    scan_pending_ = true;
  }
}

void EspWifi::issue_scan() {
  wifi_scan_config_t sc = {};
  sc.show_hidden = false;
  sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  if (!check(esp_wifi_scan_start(&sc, false), "scan_start")) {
    scanning_ = false;
  }
}

int8_t EspWifi::rssi() const {
  wifi_ap_record_t ap = {};
  if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return 0;
  return ap.rssi;
}

void EspWifi::discard_scan() { esp_wifi_clear_ap_list(); }

size_t EspWifi::collect_scan(RawScanEntry* out, size_t cap) {
  // Only the actor calls this, once per scan: one static list, no heap.
  static wifi_ap_record_t recs[kScanCollectMax];
  uint16_t n = static_cast<uint16_t>(cap < kScanCollectMax ? cap
                                                           : kScanCollectMax);
  // Frees the driver's list, also the entries beyond `n`.
  if (esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) return 0;
  for (uint16_t i = 0; i < n; ++i) {
    RawScanEntry& e = out[i];
    e = RawScanEntry{};
    size_t len = strnlen(reinterpret_cast<const char*>(recs[i].ssid),
                         sizeof recs[i].ssid);
    if (len > e.ssid.size()) len = e.ssid.size();
    std::memcpy(e.ssid.data(), recs[i].ssid, len);
    e.ssid_len = static_cast<uint8_t>(len);
    e.rssi = recs[i].rssi;
    e.secure = recs[i].authmode != WIFI_AUTH_OPEN;
  }
  return n;
}

}  // namespace e4m::net::detail
