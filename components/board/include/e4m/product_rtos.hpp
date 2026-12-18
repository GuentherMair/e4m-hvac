#pragma once

// Tasks of this firmware; those of the platform are in e4m/rtos.hpp.
namespace e4m::rtos {

constexpr int kPrioHvac = 6;
constexpr int kPrioSensors = 3;
constexpr int kPrioOutdoor = 2;
constexpr int kCoreHvac = 1;  // UART actor away from Wi-Fi on core 0
constexpr int kStackHvac = 4096;
constexpr int kStackSensors = 4096;
constexpr int kStackSensorsBsec = 8192;  // measure the high-water mark
constexpr int kStackOutdoor = 8192;  // TLS handshake; measure the mark

}  // namespace e4m::rtos
