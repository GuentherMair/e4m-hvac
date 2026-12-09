#pragma once

namespace e4m::rtos {

// Relative priorities; IDF's own tasks (Wi-Fi, lwIP, esp_timer) sit above 18.
constexpr int kPrioHvac = 6;
constexpr int kPrioAppEvents = 5;
constexpr int kPrioHttpd = 5;
constexpr int kPrioNet = 4;
constexpr int kPrioMqttBridge = 4;
constexpr int kPrioUiButton = 4;
constexpr int kPrioSensors = 3;
constexpr int kPrioSse = 3;
constexpr int kPrioOutdoor = 2;
constexpr int kPrioDns = 3;

constexpr int kCoreHvac = 1;  // UART actor away from Wi-Fi on core 0

constexpr int kStackAppEvents = 4608;  // 2332 B used worst case + 2048
constexpr int kStackHvac = 4096;
constexpr int kStackSensors = 4096;
constexpr int kStackSensorsBsec = 8192;  // measure the high-water mark
constexpr int kStackHttpd = 8192;
constexpr int kStackNet = 5120;  // 27 % free at 4096 with the AP only
constexpr int kStackMqttBridge = 8192;  // 4.4 KB used before any traffic
constexpr int kStackSse = 6144;
constexpr int kStackOutdoor = 8192;  // TLS handshake; measure the mark
constexpr int kStackDns = 3584;
constexpr int kStackUiButton = 3072;

// Measured peak: 4 events in flight (a burst of 300 value posts); latest-
// value events queue one notification each. 2 x peak, at least 16.
constexpr int kQueueAppEvents = 16;

}  // namespace e4m::rtos
