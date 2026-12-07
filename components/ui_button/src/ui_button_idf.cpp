#include "e4m/ui_button/start.hpp"

#include "driver/gpio.h"
#include "e4m/board.hpp"
#include "e4m/bus.hpp"
#include "e4m/rtos.hpp"
#include "e4m/ui_button/button.hpp"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace e4m::ui_button {
namespace {

const char* const kTag = "ui_button";

constexpr gpio_num_t kPin = static_cast<gpio_num_t>(board::kButtonPin);
constexpr uint32_t kPostWaitMs = 10;

TaskHandle_t g_task = nullptr;

// ISR: wake the task, nothing else. The task re-reads the pin itself.
void IRAM_ATTR on_edge(void*) {
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(g_task, &woken);
  portYIELD_FROM_ISR(woken);
}

// Rounds up so the task never wakes before the deadline.
TickType_t ticks_until(uint64_t due_us, uint64_t now_us) {
  if (due_us <= now_us) return 0;
  const uint64_t ms = (due_us - now_us + 999) / 1000;
  return pdMS_TO_TICKS(ms) + 1;
}

void post_events(const Fired& fired) {
  if (fired.setup) {
    ESP_LOGI(kTag, "setup hold reached");
    if (!bus::post(UiEvent::BtnSetup, kPostWaitMs)) {
      ESP_LOGE(kTag, "BtnSetup not delivered");
    }
  }
  if (fired.reset) {
    ESP_LOGW(kTag, "reset hold reached");
    if (!bus::post(UiEvent::BtnReset, kPostWaitMs)) {
      ESP_LOGE(kTag, "BtnReset not delivered");
    }
  }
}

// Owns the Button. Every wake samples the pin: a bounce that returns to the
// old level cancels the pending edge inside Button::feed.
void run(void*) {
  Button button;
  TickType_t wait = 0;  // sample once at start: the button may be held
  for (;;) {
    ulTaskNotifyTake(pdTRUE, wait);
    const uint64_t now = static_cast<uint64_t>(esp_timer_get_time());
    post_events(button.feed(gpio_get_level(kPin) == 0, now));

    const auto due = button.next_due_us();
    wait = due ? ticks_until(*due, static_cast<uint64_t>(esp_timer_get_time()))
               : portMAX_DELAY;
  }
}

}  // namespace

bool start() {
  if (g_task != nullptr) return true;
  if (!bus::init()) return false;

  gpio_config_t cfg = {};
  cfg.pin_bit_mask = 1ULL << kPin;
  cfg.mode = GPIO_MODE_INPUT;
  cfg.pull_up_en = GPIO_PULLUP_ENABLE;  // an external pull-up exists too
  cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
  cfg.intr_type = GPIO_INTR_ANYEDGE;
  esp_err_t err = gpio_config(&cfg);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "gpio_config failed: %s", esp_err_to_name(err));
    return false;
  }

  TaskHandle_t task = nullptr;
  if (xTaskCreate(&run, "ui_btn", rtos::kStackUiButton, nullptr,
                  rtos::kPrioUiButton, &task) != pdPASS) {
    ESP_LOGE(kTag, "task creation failed");
    return false;
  }
  g_task = task;

  // The service may already be installed by another component.
  err = gpio_install_isr_service(0);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(kTag, "isr service failed: %s", esp_err_to_name(err));
    g_task = nullptr;
    vTaskDelete(task);
    return false;
  }
  err = gpio_isr_handler_add(kPin, &on_edge, nullptr);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "isr handler failed: %s", esp_err_to_name(err));
    g_task = nullptr;
    vTaskDelete(task);
    return false;
  }
  return true;
}

}  // namespace e4m::ui_button
