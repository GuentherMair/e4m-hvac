#include "e4m/logbus/start.hpp"

#include <cstdarg>
#include <cstdio>
#include <new>

#include "e4m/logbus/idf_line.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace e4m::logbus {
namespace {

// Long enough for a 160 char line plus the "X (ms) " prefix.
constexpr size_t kFormatBytes = 224;
constexpr TickType_t kLockWait = pdMS_TO_TICKS(20);

LogBus* g_bus = nullptr;
vprintf_like_t g_serial = &vprintf;
StaticSemaphore_t g_lock_storage;
SemaphoreHandle_t g_lock = nullptr;
// Only touched while g_lock is held.
char g_line[kFormatBytes];

esp_log_level_t to_esp(Level level) {
  switch (level) {
    case Level::Error: return ESP_LOG_ERROR;
    case Level::Warn: return ESP_LOG_WARN;
    case Level::Info: return ESP_LOG_INFO;
    case Level::Debug: return ESP_LOG_DEBUG;
  }
  return ESP_LOG_INFO;
}

// g_lock held. Formats once, then hands level and text to the Bus.
void push(const char* format, va_list args) {
  const uint64_t t_us = static_cast<uint64_t>(esp_timer_get_time());
  const int n = vsnprintf(g_line, sizeof g_line, format, args);
  if (n < 0) return;
  size_t len = static_cast<size_t>(n) < sizeof g_line ? static_cast<size_t>(n)
                                                      : sizeof g_line - 1;
  const IdfLine line = parse_idf_line(g_line, len);
  if (!line.text.empty()) g_bus->log(line.level, line.text, t_us);
}

int hook(const char* format, va_list args) {
  va_list copy;
  va_copy(copy, args);
  const int written = g_serial(format, args);

  // Interrupt context, early boot, or a sink that logs: serial only.
  const bool can_push =
      !xPortInIsrContext() &&
      xTaskGetSchedulerState() == taskSCHEDULER_RUNNING &&
      xSemaphoreGetMutexHolder(g_lock) != xTaskGetCurrentTaskHandle();
  if (can_push && xSemaphoreTake(g_lock, kLockWait) == pdTRUE) {
    push(format, copy);
    xSemaphoreGive(g_lock);
  }
  va_end(copy);
  return written;
}

}  // namespace

LogBus* start() {
  if (g_bus != nullptr) return g_bus;
  auto* bus = new (std::nothrow) LogBus();
  if (bus == nullptr) return nullptr;
  g_lock = xSemaphoreCreateMutexStatic(&g_lock_storage);
  g_bus = bus;
  g_serial = esp_log_set_vprintf(&hook);
  return g_bus;
}

void lock() {
  if (g_lock != nullptr) xSemaphoreTake(g_lock, portMAX_DELAY);
}

void unlock() {
  if (g_lock != nullptr) xSemaphoreGive(g_lock);
}

void set_level(Level level) {
  if (g_bus == nullptr) return;
  {
    Guard guard;
    g_bus->set_level(level);
  }
  esp_log_level_set("*", to_esp(level));
}

Level level() {
  if (g_bus == nullptr) return Level::Info;
  Guard guard;
  return g_bus->level();
}

}  // namespace e4m::logbus
