#include "net_services.hpp"

#include <sys/time.h>

#include <cstring>

#include "e4m/bus.hpp"
#include "e4m/events.hpp"
#include "esp_log.h"
#include "esp_sntp.h"
#include "mdns.h"

namespace e4m::net::detail {
namespace {

const char* const kTag = "net_svc";

bool g_mdns_ready = false;
bool g_sntp_on = false;
// lwIP keeps the pointer, not a copy.
char g_ntp_server[65];

void on_time_synced(struct timeval* tv) {
  // lwIP tcpip thread: waits only while the bus queue is full, and SNTP will
  // not repeat for an hour; the bus never logs on this path.
  const TimeSynced payload{static_cast<int64_t>(tv->tv_sec)};
  bus::post(SysEvent::TimeSynced, payload, bus::kCriticalWaitMs);
}

}  // namespace

void mdns_apply(const char* hostname) {
  const bool first = !g_mdns_ready;
  if (first) {
    const esp_err_t err = mdns_init();
    if (err != ESP_OK) {
      ESP_LOGE(kTag, "mdns_init: %s", esp_err_to_name(err));
      return;
    }
    g_mdns_ready = true;
  }
  // The service needs the instance name, so set the names before adding it.
  if (mdns_hostname_set(hostname) != ESP_OK ||
      mdns_instance_name_set(hostname) != ESP_OK) {
    ESP_LOGE(kTag, "mdns hostname not set");
    return;
  }
  if (first) {
    const esp_err_t svc = mdns_service_add(nullptr, "_http", "_tcp", 80,
                                           nullptr, 0);
    if (svc != ESP_OK) {
      ESP_LOGE(kTag, "mdns_service_add: %s", esp_err_to_name(svc));
    }
  }
}

void sntp_apply(const char* server) {
  if (server[0] == '\0') {
    if (g_sntp_on) {
      esp_sntp_stop();
      g_sntp_on = false;
      ESP_LOGI(kTag, "sntp off");
    }
    return;
  }
  if (g_sntp_on && std::strcmp(g_ntp_server, server) == 0) return;
  if (g_sntp_on) esp_sntp_stop();
  std::strncpy(g_ntp_server, server, sizeof g_ntp_server - 1);
  g_ntp_server[sizeof g_ntp_server - 1] = '\0';
  esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, g_ntp_server);
  esp_sntp_set_time_sync_notification_cb(on_time_synced);
  esp_sntp_init();
  g_sntp_on = true;
  ESP_LOGI(kTag, "sntp on: %s", g_ntp_server);
}

}  // namespace e4m::net::detail
