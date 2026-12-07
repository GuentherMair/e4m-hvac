#include "i2c_bus.hpp"

#include "e4m/board.hpp"
#include "esp_log.h"

namespace e4m::sensors {

namespace {

constexpr const char* kTag = "sensors.i2c";
constexpr uint32_t kSpeedHz = 400000;
constexpr int kXferTimeoutMs = 50;
constexpr uint32_t kGlitchCycles = 7;
// A bus left hung by a dead slave is reset after this many failures in a row.
constexpr uint32_t kResetEvery = 8;

}  // namespace

bool I2cBus::open() {
  if (bus_) return true;
  i2c_master_bus_config_t cfg = {};
  cfg.i2c_port = I2C_NUM_0;
  cfg.sda_io_num = static_cast<gpio_num_t>(board::kI2cSdaPin);
  cfg.scl_io_num = static_cast<gpio_num_t>(board::kI2cSclPin);
  cfg.clk_source = I2C_CLK_SRC_DEFAULT;
  cfg.glitch_ignore_cnt = kGlitchCycles;
  cfg.flags.enable_internal_pullup = true;
  const esp_err_t err = i2c_new_master_bus(&cfg, &bus_);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "i2c_new_master_bus: %s", esp_err_to_name(err));
    bus_ = nullptr;
    return false;
  }
  ESP_LOGI(kTag, "I2C0 sda=GPIO%d scl=GPIO%d %u kHz", board::kI2cSdaPin,
           board::kI2cSclPin, static_cast<unsigned>(kSpeedHz / 1000));
  return true;
}

i2c_master_dev_handle_t I2cBus::device(uint8_t addr) {
  Slot* free_slot = nullptr;
  for (Slot& s : slots_) {
    if (s.dev && s.addr == addr) return s.dev;
    if (!s.dev && !free_slot) free_slot = &s;
  }
  if (!bus_ || !free_slot) return nullptr;
  i2c_device_config_t dc = {};
  dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dc.device_address = addr;
  dc.scl_speed_hz = kSpeedHz;
  i2c_master_dev_handle_t h = nullptr;
  const esp_err_t err = i2c_master_bus_add_device(bus_, &dc, &h);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "add device 0x%02x: %s", addr, esp_err_to_name(err));
    return nullptr;
  }
  free_slot->addr = addr;
  free_slot->dev = h;
  return h;
}

// The sync driver reports a NACK as ESP_ERR_INVALID_STATE; a stuck bus looks
// the same, which is why repeated failures trigger a bus reset.
I2cStatus I2cBus::finish(esp_err_t err, uint8_t addr) {
  if (err == ESP_OK) {
    fail_streak_ = 0;
    return I2cStatus::Ok;
  }
  ESP_LOGD(kTag, "0x%02x: %s", addr, esp_err_to_name(err));
  if (++fail_streak_ % kResetEvery == 0 && bus_) {
    const esp_err_t r = i2c_master_bus_reset(bus_);
    if (r != ESP_OK) ESP_LOGW(kTag, "bus reset: %s", esp_err_to_name(r));
  }
  switch (err) {
    case ESP_ERR_TIMEOUT:
      return I2cStatus::Timeout;
    case ESP_ERR_INVALID_STATE:
    case ESP_ERR_NOT_FOUND:
      return I2cStatus::Nack;
    default:
      return I2cStatus::Error;
  }
}

I2cStatus I2cBus::write(uint8_t addr, const uint8_t* data, size_t len) {
  if (len == 0) {  // address-only write: a presence probe
    return finish(i2c_master_probe(bus_, addr, kXferTimeoutMs), addr);
  }
  i2c_master_dev_handle_t h = device(addr);
  if (!h || !data) return I2cStatus::Error;
  return finish(i2c_master_transmit(h, data, len, kXferTimeoutMs), addr);
}

I2cStatus I2cBus::read(uint8_t addr, uint8_t* buf, size_t len) {
  i2c_master_dev_handle_t h = device(addr);
  if (!h || !buf || len == 0) return I2cStatus::Error;
  return finish(i2c_master_receive(h, buf, len, kXferTimeoutMs), addr);
}

I2cStatus I2cBus::write_read(uint8_t addr, const uint8_t* wdata, size_t wlen,
                             uint8_t* rbuf, size_t rlen) {
  if (wlen == 0) return read(addr, rbuf, rlen);
  i2c_master_dev_handle_t h = device(addr);
  if (!h || !wdata || !rbuf || rlen == 0) return I2cStatus::Error;
  return finish(
      i2c_master_transmit_receive(h, wdata, wlen, rbuf, rlen, kXferTimeoutMs),
      addr);
}

}  // namespace e4m::sensors
