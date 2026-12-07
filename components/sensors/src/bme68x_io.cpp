#include "bme68x_io.hpp"

#ifdef E4M_SENSOR_BME688

#include <array>
#include <cstring>

#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace e4m::sensors {

namespace {

constexpr const char* kTag = "sensors.bme68x";
constexpr std::array<uint8_t, 2> kAddrs{{BME68X_I2C_ADDR_HIGH,
                                         BME68X_I2C_ADDR_LOW}};
// Largest register burst the SensorAPI writes (its interleave buffer is 20).
constexpr uint32_t kMaxWrite = 32;
constexpr int8_t kAmbientC = 25;

int8_t io_read(uint8_t reg, uint8_t* data, uint32_t len, void* p) {
  const auto* l = static_cast<const Bme68xLink*>(p);
  return l->bus->write_read(l->addr, &reg, 1, data, len) == I2cStatus::Ok
             ? BME68X_INTF_RET_SUCCESS
             : -1;
}

// The API passes register and data bytes already interleaved as it needs
// them on the wire; they go out as one transaction after the first register.
int8_t io_write(uint8_t reg, const uint8_t* data, uint32_t len, void* p) {
  const auto* l = static_cast<const Bme68xLink*>(p);
  if (len > kMaxWrite) return -1;
  std::array<uint8_t, 1 + kMaxWrite> buf;
  buf[0] = reg;
  if (len) std::memcpy(&buf[1], data, len);
  return l->bus->write(l->addr, buf.data(), len + 1) == I2cStatus::Ok
             ? BME68X_INTF_RET_SUCCESS
             : -1;
}

void io_delay(uint32_t us, void*) {
  if (us >= 1000) {
    vTaskDelay(pdMS_TO_TICKS((us + 999) / 1000));
  } else {
    esp_rom_delay_us(us);
  }
}

}  // namespace

bool bme68x_open(bme68x_dev& dev, Bme68xLink& link) {
  for (const uint8_t addr : kAddrs) {
    link.addr = addr;
    dev = bme68x_dev{};
    dev.intf = BME68X_I2C_INTF;
    dev.intf_ptr = &link;
    dev.read = io_read;
    dev.write = io_write;
    dev.delay_us = io_delay;
    dev.amb_temp = kAmbientC;
    const int8_t rc = bme68x_init(&dev);
    if (rc == BME68X_OK) {
      ESP_LOGI(kTag, "BME68x at 0x%02x, chip id 0x%02x, variant %u", addr,
               dev.chip_id, static_cast<unsigned>(dev.variant_id));
      return true;
    }
    ESP_LOGD(kTag, "0x%02x: bme68x_init rc=%d", addr, static_cast<int>(rc));
  }
  return false;
}

}  // namespace e4m::sensors

#endif  // E4M_SENSOR_BME688
