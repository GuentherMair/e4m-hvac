// Throwaway bring-up diagnostic: env `hwcheck`, replaces main/main.cpp.
// Checks the legacy pin assumptions on the board (docs/spec/decisions.md).
#include <cinttypes>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "e4m/board.hpp"
#include "e4m/product.hpp"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

const char* const kTag = "HWCHECK";

void delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

void report_chip() {
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  uint32_t flash_size = 0;
  esp_flash_get_size(nullptr, &flash_size);
  uint32_t flash_phys = 0;
  esp_flash_get_physical_size(nullptr, &flash_phys);
  ESP_LOGI(kTag, "chip model=%d cores=%d rev=%d features=0x%" PRIx32,
           chip.model, chip.cores, chip.revision, chip.features);
  ESP_LOGI(kTag, "flash size=%" PRIu32 " B physical=%" PRIu32 " B", flash_size,
           flash_phys);
  ESP_LOGI(kTag, "psram total=%u B (0 means none)",
           static_cast<unsigned>(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)));
  ESP_LOGI(kTag, "heap internal free=%u largest=%u",
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
           static_cast<unsigned>(
               heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

// Level with no pull, pull-up and pull-down: tells idle state and external
// pull-ups apart.
void report_gpio(const char* name, int pin) {
  const gpio_num_t g = static_cast<gpio_num_t>(pin);
  int level[3] = {};
  const gpio_pull_mode_t modes[3] = {GPIO_FLOATING, GPIO_PULLUP_ONLY,
                                     GPIO_PULLDOWN_ONLY};
  gpio_reset_pin(g);
  gpio_set_direction(g, GPIO_MODE_INPUT);
  for (int i = 0; i < 3; ++i) {
    gpio_set_pull_mode(g, modes[i]);
    delay_ms(20);
    level[i] = gpio_get_level(g);
  }
  gpio_set_pull_mode(g, GPIO_FLOATING);
  ESP_LOGI(kTag, "gpio %-6s pin=%2d float=%d pullup=%d pulldown=%d", name, pin,
           level[0], level[1], level[2]);
}

void scan_i2c() {
  i2c_master_bus_config_t cfg = {};
  cfg.i2c_port = I2C_NUM_0;
  cfg.sda_io_num = static_cast<gpio_num_t>(e4m::board::kI2cSdaPin);
  cfg.scl_io_num = static_cast<gpio_num_t>(e4m::board::kI2cSclPin);
  cfg.clk_source = I2C_CLK_SRC_DEFAULT;
  cfg.glitch_ignore_cnt = 7;
  cfg.flags.enable_internal_pullup = true;
  i2c_master_bus_handle_t bus = nullptr;
  esp_err_t err = i2c_new_master_bus(&cfg, &bus);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "i2c bus init failed: %s", esp_err_to_name(err));
    return;
  }
  int found = 0;
  for (uint8_t addr = 0x03; addr <= 0x77; ++addr) {
    if (i2c_master_probe(bus, addr, 50) == ESP_OK) {
      ESP_LOGI(kTag, "i2c device at 0x%02x", addr);
      ++found;
    }
  }
  ESP_LOGI(kTag, "i2c scan sda=%d scl=%d: %d device(s)", e4m::board::kI2cSdaPin,
           e4m::board::kI2cSclPin, found);
  i2c_del_master_bus(bus);
}

// WS2812 at 10 MHz ticks: 0 = 0.3/0.9 us, 1 = 0.9/0.3 us, wire order GRB.
void blink_led() {
  rmt_tx_channel_config_t tx_cfg = {};
  tx_cfg.gpio_num = static_cast<gpio_num_t>(e4m::product::kLedPin);
  tx_cfg.clk_src = RMT_CLK_SRC_DEFAULT;
  tx_cfg.resolution_hz = 10 * 1000 * 1000;
  tx_cfg.mem_block_symbols = 64;
  tx_cfg.trans_queue_depth = 2;
  rmt_channel_handle_t chan = nullptr;
  if (rmt_new_tx_channel(&tx_cfg, &chan) != ESP_OK) {
    ESP_LOGE(kTag, "rmt channel failed");
    return;
  }
  rmt_bytes_encoder_config_t enc_cfg = {};
  enc_cfg.bit0.level0 = 1;
  enc_cfg.bit0.duration0 = 3;
  enc_cfg.bit0.level1 = 0;
  enc_cfg.bit0.duration1 = 9;
  enc_cfg.bit1.level0 = 1;
  enc_cfg.bit1.duration0 = 9;
  enc_cfg.bit1.level1 = 0;
  enc_cfg.bit1.duration1 = 3;
  enc_cfg.flags.msb_first = 1;
  rmt_encoder_handle_t enc = nullptr;
  ESP_ERROR_CHECK(rmt_new_bytes_encoder(&enc_cfg, &enc));
  ESP_ERROR_CHECK(rmt_enable(chan));

  struct Colour {
    const char* name;
    uint8_t grb[3];
  };
  // Brightness 40 of 255, as the M5 library caps it.
  const Colour colours[] = {{"red", {0, 40, 0}},
                            {"green", {40, 0, 0}},
                            {"blue", {0, 0, 40}},
                            {"off", {0, 0, 0}}};
  rmt_transmit_config_t tx = {};
  for (int round = 0; round < 3; ++round) {
    for (const Colour& c : colours) {
      ESP_LOGI(kTag, "led gpio %d -> %s", e4m::product::kLedPin, c.name);
      ESP_ERROR_CHECK(rmt_transmit(chan, enc, c.grb, sizeof(c.grb), &tx));
      ESP_ERROR_CHECK(rmt_tx_wait_all_done(chan, 200));
      delay_ms(1000);
    }
  }
  rmt_disable(chan);
  rmt_del_channel(chan);
}

}  // namespace

extern "C" void app_main() {
  const esp_reset_reason_t reason = esp_reset_reason();
  ESP_LOGI(kTag, "boot, reset reason code %d (3 = software)",
           static_cast<int>(reason));

  if (reason == ESP_RST_SW) {
    ESP_LOGI(kTag, "software reset confirmed: esp_restart() works");
    return;
  }
  report_chip();
  report_gpio("button", e4m::product::kButtonPin);
  report_gpio("sda", e4m::board::kI2cSdaPin);
  report_gpio("scl", e4m::board::kI2cSclPin);
  report_gpio("hvac_rx", e4m::board::kHvacRxPin);
  report_gpio("hvac_tx", e4m::board::kHvacTxPin);
  scan_i2c();
  blink_led();
  ESP_LOGI(kTag, "checks done, restarting in software");
  delay_ms(500);
  esp_restart();
}
