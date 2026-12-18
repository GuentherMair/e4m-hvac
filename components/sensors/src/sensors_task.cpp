#include <atomic>
#include <cmath>
#include <cstring>
#include <ctime>

#include "e4m/board.hpp"
#include "e4m/bus.hpp"
#include "e4m/product_events.hpp"
#include "e4m/product_rtos.hpp"
#include "e4m/sensors/bme688.hpp"
#include "e4m/sensors/config.hpp"
#include "e4m/sensors/env4.hpp"
#include "e4m/sensors/scheduler.hpp"
#include "e4m/sensors/start.hpp"
#include "e4m/sensors/state_policy.hpp"
#include "e4m/sensors/wait.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bus.hpp"

#if defined(E4M_SENSOR_BME688) && defined(E4M_BSEC2)
#include "bme688_bsec.hpp"
#elif defined(E4M_SENSOR_BME688)
#include "bme688_raw.hpp"
#endif

namespace e4m::sensors {

namespace {

constexpr const char* kTag = "sensors";

constexpr uint32_t kMaxSleepMs = 60000;
constexpr uint32_t kPostWaitMs = 20;
// Consecutive zero-wait loops before one tick of sleep is forced.
constexpr uint32_t kMaxSpins = 256;
constexpr uint32_t kNotifyConfig = 1u << 0;
constexpr uint32_t kNotifyRepublish = 1u << 2;
constexpr uint32_t kNotifyOutdoor = 1u << 3;
#if defined(E4M_BSEC2)
constexpr uint32_t kNotifySaveState = 1u << 1;
#endif

#if defined(E4M_BSEC2)
constexpr int kStackBytes = rtos::kStackSensorsBsec;
#else
constexpr int kStackBytes = rtos::kStackSensors;
#endif

uint64_t now_us() { return static_cast<uint64_t>(esp_timer_get_time()); }

class BusSink final : public ISensorSink {
 public:
  void on_presence(bool present, SensorKind kind) override {
    ESP_LOGI(kTag, "sensor %s (kind %u)", present ? "present" : "absent",
             static_cast<unsigned>(kind));
    post(SensorEvent::Present, SensorPresent{present, kind},
         bus::kCriticalWaitMs);
  }
  void on_reading(const EnvReading& r) override {
    post(SensorEvent::Reading, SensorReading{r}, kPostWaitMs);
    if (!stack_logged_) {
      stack_logged_ = true;
      ESP_LOGI(kTag, "first reading, stack high-water %u B free",
               static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    }
  }

 private:
  template <class P>
  void post(SensorEvent id, const P& payload, uint32_t wait_ms) {
    if (bus::post(id, payload, wait_ms)) return;
    ESP_LOGW(kTag, "event bus full, dropped sensor event %d",
             static_cast<int>(id));
  }

  bool stack_logged_ = false;
};

struct Runtime {
  I2cBus i2c;
  BusSink sink;
#if defined(E4M_SENSOR_ENV4)
  Env4Sensor sensor{i2c};
#elif defined(E4M_BSEC2)
  BsecStateStore store;
  Bme688Bsec backend{i2c, store};
  Bme688Sensor sensor{backend};
#else
  Bme688Raw backend{i2c};
  Bme688Sensor sensor{backend};
#endif
  SensorScheduler sched{sensor, sink};
  Deps deps;
  TaskHandle_t task = nullptr;
  bool started = false;
  std::atomic<bool> running{false};
};

Runtime g;

// The newest outdoor value: written on the bus task, taken by the owner.
struct OutdoorValue {
  OutdoorSource source = OutdoorSource::None;
  float value_c = kNaN;
  uint64_t at_us = 0;
  bool pending = false;
};
portMUX_TYPE g_outdoor_mux = portMUX_INITIALIZER_UNLOCKED;
OutdoorValue g_outdoor;

// ---- bus side: notify the task and return --------------------------------

void notify(uint32_t bits) {
  if (g.running.load()) xTaskNotify(g.task, bits, eSetBits);
}

void on_sys(void*, int32_t id, const void* data, size_t size) {
  switch (static_cast<SysEvent>(id)) {
    case SysEvent::ConfigChanged: {
      ConfigChanged c;
      if (!data || size != sizeof c) return;
      std::memcpy(&c, data, sizeof c);
      // The time zone lives in the net group; the season follows it.
      if (c.group == kEnvGroup || c.group == ConfigGroup::Net) {
        notify(kNotifyConfig);
      }
      break;
    }
    // Consumers that subscribed after our one-shot events ask for them again.
    case SysEvent::BootDone:
      notify(kNotifyRepublish);
      break;
#if defined(E4M_BSEC2)
    case SysEvent::Rebooting: {
      Rebooting r;
      if (!data || size != sizeof r) return;
      std::memcpy(&r, data, sizeof r);
      if (save_before_reboot(r.reason)) notify(kNotifySaveState);
      break;
    }
#endif
    default:
      break;
  }
}

void on_cmd(void*, int32_t id, const void* data, size_t size) {
  if (static_cast<CmdEvent>(id) != CmdEvent::OutdoorTemp) return;
  OutdoorTempCmd c;
  if (!data || size != sizeof c) return;
  std::memcpy(&c, data, sizeof c);
  if (!std::isfinite(c.value_c)) return;
  portENTER_CRITICAL(&g_outdoor_mux);
  g_outdoor = OutdoorValue{c.source, c.value_c, now_us(), true};
  portEXIT_CRITICAL(&g_outdoor_mux);
  notify(kNotifyOutdoor);
}

// ---- task -------------------------------------------------------------------

void refresh_settings() {
  if (!g.deps.env) return;
  EnvSettingsView v;
  if (!g.deps.env(g.deps.ctx, &v)) {
    ESP_LOGW(kTag, "env settings unavailable, keeping the current ones");
    return;
  }
  g.sched.set_settings(v);
}

void take_outdoor() {
  portENTER_CRITICAL(&g_outdoor_mux);
  const OutdoorValue v = g_outdoor;
  g_outdoor.pending = false;
  portEXIT_CRITICAL(&g_outdoor_mux);
  if (v.pending) g.sched.set_outdoor(v.source, v.value_c, v.at_us);
}

void task_main(void*) {
  refresh_settings();
  ESP_LOGI(kTag, "task running, stack high-water %u B free",
           static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));

  uint64_t wake = 0;
  uint32_t spins = 0;
  for (;;) {
    uint32_t ms = ms_until(wake, now_us(), kMaxSleepMs);
    if (ms == 0) {
      if (++spins > kMaxSpins) {
        ms = 1;
        spins = 0;
      }
    } else {
      spins = 0;
    }
    uint32_t bits = 0;
    if (xTaskNotifyWait(0, UINT32_MAX, &bits, pdMS_TO_TICKS(ms)) != pdTRUE) {
      bits = 0;
    }
    if (bits & kNotifyConfig) refresh_settings();
    if (bits & kNotifyOutdoor) take_outdoor();
    if (bits & kNotifyRepublish) g.sched.republish();
#if defined(E4M_BSEC2)
    if (bits & kNotifySaveState) g.backend.save_state_now(now_us());
#endif
    g.sched.set_wall_clock(static_cast<int64_t>(std::time(nullptr)));
    wake = g.sched.tick(now_us());
  }
}

}  // namespace

bool start(const Deps& deps) {
  if (g.started) return true;
  if (!bus::init()) {
    ESP_LOGE(kTag, "event bus init failed");
    return false;
  }
  g.deps = deps;
  if (!g.i2c.open()) return false;
  if (!bus::subscribe(bus::Base::Sys, on_sys, nullptr) ||
      !bus::subscribe(bus::base_of<CmdEvent>(), on_cmd, nullptr)) {
    ESP_LOGE(kTag, "bus subscribe failed");
    return false;
  }
  if (xTaskCreate(task_main, "sensors", kStackBytes, nullptr,
                  rtos::kPrioSensors, &g.task) != pdPASS) {
    ESP_LOGE(kTag, "task creation failed");
    return false;
  }
  g.running.store(true);
  g.started = true;
  return true;
}

}  // namespace e4m::sensors
