#include "uart_port.hpp"

#include "driver/gpio.h"
#include "e4m/board.hpp"
#include "esp_log.h"

namespace e4m::hvac {

namespace {

constexpr const char* kTag = "hvac.uart";
constexpr uint32_t kBaudInitial = 2400;
constexpr int kRxBufBytes = 256;  // driver requires > the 128 byte HW FIFO
constexpr int kEventDepth = 16;
// Idle time that ends an rx burst, in symbol times (about 14 ms at 2400).
constexpr uint8_t kRxTimeoutSymbols = 3;
constexpr TickType_t kTxDrainTicks = pdMS_TO_TICKS(200);

}  // namespace

bool UartPort::open(QueueHandle_t* events) {
  uart_config_t cfg = {};
  cfg.baud_rate = kBaudInitial;
  cfg.data_bits = UART_DATA_8_BITS;
  cfg.parity = UART_PARITY_EVEN;
  cfg.stop_bits = UART_STOP_BITS_1;
  cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  cfg.source_clk = UART_SCLK_DEFAULT;

  esp_err_t err = uart_param_config(kPort, &cfg);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "uart_param_config: %s", esp_err_to_name(err));
    return false;
  }
  err = uart_set_pin(kPort, board::kHvacTxPin, board::kHvacRxPin,
                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "uart_set_pin: %s", esp_err_to_name(err));
    return false;
  }
  // RX floats without a pull-up (seen: mains hum, no reply from the unit).
  err = gpio_set_pull_mode(static_cast<gpio_num_t>(board::kHvacRxPin),
                           GPIO_PULLUP_ONLY);
  if (err != ESP_OK) {
    ESP_LOGW(kTag, "gpio_set_pull_mode: %s", esp_err_to_name(err));
  }
  // No tx ring: a 22 byte packet fits the FIFO, so write() returns at once.
  err = uart_driver_install(kPort, kRxBufBytes, 0, kEventDepth, events, 0);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "uart_driver_install: %s", esp_err_to_name(err));
    return false;
  }
  err = uart_set_rx_timeout(kPort, kRxTimeoutSymbols);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "uart_set_rx_timeout: %s", esp_err_to_name(err));
    uart_driver_delete(kPort);
    return false;
  }
  ESP_LOGI(kTag, "UART%d 8E1 rx=GPIO%d tx=GPIO%d", static_cast<int>(kPort),
           board::kHvacRxPin, board::kHvacTxPin);
  return true;
}

size_t UartPort::write(const uint8_t* data, size_t n) {
  if (n == 0) return 0;
  const int w = uart_write_bytes(kPort, data, n);
  if (w < 0) {
    ESP_LOGE(kTag, "uart_write_bytes failed");
    return 0;
  }
  return static_cast<size_t>(w);
}

size_t UartPort::read(uint8_t* out, size_t cap) {
  if (cap == 0) return 0;
  const int r = uart_read_bytes(kPort, out, static_cast<uint32_t>(cap), 0);
  return r > 0 ? static_cast<size_t>(r) : 0;
}

void UartPort::set_baud(uint32_t baud) {
  // Let a packet still on the wire finish before the divider changes.
  uart_wait_tx_done(kPort, kTxDrainTicks);
  const esp_err_t err = uart_set_baudrate(kPort, baud);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "uart_set_baudrate(%u): %s", static_cast<unsigned>(baud),
             esp_err_to_name(err));
  }
  flush_rx();
}

void UartPort::flush_rx() {
  const esp_err_t err = uart_flush_input(kPort);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "uart_flush_input: %s", esp_err_to_name(err));
  }
}

}  // namespace e4m::hvac
