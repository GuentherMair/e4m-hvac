#include "dns_server.hpp"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>

#include "e4m/net/captive.hpp"
#include "e4m/rtos.hpp"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

namespace e4m::net::detail {
namespace {

const char* const kTag = "net_dns";
constexpr int kDnsPort = 53;

std::atomic<bool> g_enabled{false};
TaskHandle_t g_task = nullptr;

// Only this task touches them: no stack cost, no allocation.
uint8_t g_rx[kDnsMaxPacket];
uint8_t g_tx[kDnsMaxPacket];

int open_socket() {
  const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (s < 0) return -1;
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  // Answer on the SoftAP only: never be an open resolver on the STA side.
  std::memcpy(&addr.sin_addr, kApIp4, sizeof kApIp4);
  addr.sin_port = htons(kDnsPort);
  if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
    close(s);
    return -1;
  }
  // Wakes the loop so a disable() is noticed within a quarter second.
  timeval tv = {0, 250 * 1000};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  return s;
}

void serve(int s) {
  while (g_enabled.load()) {
    sockaddr_in from = {};
    socklen_t from_len = sizeof from;
    const int n = recvfrom(s, g_rx, sizeof g_rx, 0,
                           reinterpret_cast<sockaddr*>(&from), &from_len);
    if (n <= 0) continue;  // timeout or error: re-check the flag
    const size_t m = captive_dns_answer(g_rx, static_cast<size_t>(n), g_tx,
                                        sizeof g_tx);
    if (m == 0) continue;
    sendto(s, g_tx, m, 0, reinterpret_cast<sockaddr*>(&from), from_len);
  }
}

void dns_task(void*) {
  for (;;) {
    while (!g_enabled.load()) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const int s = open_socket();
    if (s < 0) {
      ESP_LOGW(kTag, "cannot bind udp/53 (errno %d), retrying", errno);
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    ESP_LOGI(kTag, "captive dns on");
    serve(s);
    close(s);
    ESP_LOGI(kTag, "captive dns off");
  }
}

}  // namespace

bool dns_task_start() {
  if (g_task != nullptr) return true;
  return xTaskCreate(dns_task, "net_dns", rtos::kStackDns, nullptr,
                     rtos::kPrioDns, &g_task) == pdPASS;
}

void dns_enable() {
  g_enabled.store(true);
  if (g_task != nullptr) xTaskNotifyGive(g_task);
}

void dns_disable() { g_enabled.store(false); }

}  // namespace e4m::net::detail
