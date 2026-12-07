#include "e4m/system/start.hpp"

#include <cstring>
#include <new>
#include <optional>

#include "e4m/bus.hpp"
#include "e4m/settings/start.hpp"
#include "e4m/system/boot_guard.hpp"
#include "e4m/system/ports.hpp"
#include "e4m/system/reboot.hpp"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"

// Lock order of the firmware (docs/spec/architecture.md):
//   api -> settings -> system (coordinator state) -> logbus
// The coordinator lock only guards its own state; erase and restart run
// with it released (the erase takes the settings lock).
namespace e4m::system {
namespace {

const char* const kTag = "system";

class EspClock final : public IClock {
 public:
  uint64_t now_us() const override {
    return static_cast<uint64_t>(esp_timer_get_time());
  }
};

class SettingsErase final : public IFactoryErase {
 public:
  bool erase_all() override {
    ESP_LOGW(kTag, "factory reset: erasing settings");
    if (!settings::factory_reset()) {
      ESP_LOGE(kTag, "factory reset: erase failed");
      return false;
    }
    return true;
  }

  // The whole partition, also when the settings facade never started or its
  // NVS handle is gone. The device reboots right after, so handles that
  // went stale here do not matter.
  bool erase_deep() override {
    ESP_LOGW(kTag, "factory reset: deep NVS erase");
    nvs_flash_deinit();  // NOT_INITIALIZED is fine
    const esp_err_t erased = nvs_flash_erase();
    const esp_err_t init = nvs_flash_init();
    if (erased != ESP_OK) {
      ESP_LOGE(kTag, "nvs_flash_erase failed: %s", esp_err_to_name(erased));
      return false;
    }
    if (init != ESP_OK) {
      ESP_LOGW(kTag, "nvs_flash_init after erase: %s", esp_err_to_name(init));
    }
    return true;
  }
};

class FreeRtosLock final : public ILock {
 public:
  void init() { h_ = xSemaphoreCreateMutexStatic(&storage_); }
  void lock() override {
    if (h_ != nullptr) xSemaphoreTake(h_, portMAX_DELAY);
  }
  void unlock() override {
    if (h_ != nullptr) xSemaphoreGive(h_);
  }

 private:
  StaticSemaphore_t storage_;
  SemaphoreHandle_t h_ = nullptr;
};

// ---- boot supervisor --------------------------------------------------
// RTC_NOINIT: kept across software resets and panics. The supervisor is
// touched by the main task (begin/boot_done) and the esp_timer task only.
RTC_NOINIT_ATTR BootRecord g_rtc_record;
std::optional<BootSupervisor> g_boot;
esp_timer_handle_t g_stable_timer = nullptr;

uint32_t build_id() {
  const esp_app_desc_t* desc = esp_app_get_description();
  uint32_t id = 0;
  std::memcpy(&id, desc->app_elf_sha256, sizeof id);
  return id;
}

void on_stable(void*) {
  const uint64_t now = static_cast<uint64_t>(esp_timer_get_time());
  if (!g_boot || !g_boot->poll_stable(now)) return;
  ESP_LOGI(kTag, "stable for %u s: boot failure counter %s",
           static_cast<unsigned>(BootSupervisor::kStableUs / 1000000),
           g_boot->mode() == BootMode::Normal ? "cleared"
                                              : "kept (safe mode)");
}

class EspRestart final : public IRestart {
 public:
  void restart(RebootReason reason) override {
    ESP_LOGW(kTag, "restarting (reason %u)", static_cast<unsigned>(reason));
    if (g_boot) g_boot->planned_restart();
    esp_restart();
  }
};

EspClock g_clock;
SettingsErase g_erase;
EspRestart g_restart;
FreeRtosLock g_lock;
SysCoordinator g_sys(g_lock);
esp_timer_handle_t g_timer = nullptr;
bool g_started = false;

// The timer exists once start() got that far, even if it failed later.
bool ready() {
  if (g_timer != nullptr) return true;
  ESP_LOGE(kTag, "request before start()");
  return false;
}

// Points the one-shot timer at the coordinator's deadline. No lock of its
// own: if another task armed meanwhile, the re-read sees a different
// deadline and arms again, so the earliest one always wins.
void arm() {
  for (;;) {
    const auto due = g_sys.due_us();
    if (!due) return;
    esp_timer_stop(g_timer);  // INVALID_STATE when idle is fine
    const int64_t wait = static_cast<int64_t>(*due) - esp_timer_get_time();
    const esp_err_t err = esp_timer_start_once(
        g_timer, wait > 0 ? static_cast<uint64_t>(wait) : 0);
    if (err != ESP_OK) {
      ESP_LOGE(kTag, "arming the reboot timer failed: %s",
               esp_err_to_name(err));
      return;
    }
    if (g_sys.due_us() == due) return;
  }
}

void announce(const std::optional<Planned>& planned) {
  if (!planned) return;
  ESP_LOGW(kTag, "reboot planned: reason %u in %u ms",
           static_cast<unsigned>(planned->reason),
           static_cast<unsigned>(planned->delay_ms));
  const Rebooting evt{planned->reason, planned->delay_ms};
  if (!bus::post(SysEvent::Rebooting, evt, bus::kCriticalWaitMs)) {
    ESP_LOGW(kTag, "Rebooting event not delivered");
  }
}

void on_due(void*) {
  const DispatchResult result = g_sys.run_due(g_clock, g_erase, g_restart);
  if (result.reset_failed) {
    ESP_LOGE(kTag, "factory reset failed, the device keeps running");
    if (!bus::post(SysEvent::FactoryResetFailed, bus::kCriticalWaitMs)) {
      ESP_LOGW(kTag, "FactoryResetFailed event not delivered");
    }
  }
  arm();
}

void on_sys(void*, int32_t id, const void* data, size_t) {
  switch (static_cast<SysEvent>(id)) {
    case SysEvent::RebootReq:
      if (data != nullptr) {
        request_reboot(bus::payload_as<RebootReq>(data).reason,
                       RebootCoordinator::kMinDelayUs);
      }
      break;
    case SysEvent::FactoryResetReq:
      request_factory_reset();
      break;
    default:
      break;
  }
}

void on_ui(void*, int32_t id, const void*, size_t) {
  if (static_cast<UiEvent>(id) == UiEvent::BtnReset) request_factory_reset();
}

}  // namespace

BootMode begin_boot() {
  if (g_boot) return g_boot->mode();
  g_boot.emplace(g_rtc_record, build_id());
  if (g_boot->mode() == BootMode::Safe) {
    ESP_LOGE(kTag,
             "SAFE MODE: %u boots in a row never proved stable; only setup, "
             "OTA and the button are available",
             static_cast<unsigned>(g_boot->failures_before()));
  } else {
    ESP_LOGI(kTag, "boot counted, %u unproven boot(s) before this one",
             static_cast<unsigned>(g_boot->failures_before()));
  }
  return g_boot->mode();
}

BootMode boot_mode() { return g_boot ? g_boot->mode() : BootMode::Normal; }

void boot_done() {
  if (!g_boot) return;
  g_boot->boot_done(static_cast<uint64_t>(esp_timer_get_time()));
  if (g_stable_timer == nullptr) {
    esp_timer_create_args_t args = {};
    args.callback = &on_stable;
    args.name = "sys_stable";
    if (esp_timer_create(&args, &g_stable_timer) != ESP_OK) {
      ESP_LOGE(kTag, "stability timer not created");
      return;
    }
  }
  const esp_err_t err =
      esp_timer_start_once(g_stable_timer, BootSupervisor::kStableUs);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "stability timer not started: %s", esp_err_to_name(err));
  }
}

bool start() {
  if (g_started) return true;

  g_lock.init();
  esp_timer_create_args_t args = {};
  args.callback = &on_due;
  args.name = "sys_reboot";
  if (esp_timer_create(&args, &g_timer) != ESP_OK || !bus::init() ||
      !bus::subscribe(bus::Base::Sys, &on_sys, nullptr) ||
      !bus::subscribe(bus::Base::Ui, &on_ui, nullptr)) {
    ESP_LOGE(kTag, "start failed");
    return false;
  }
  g_started = true;
  return true;
}

void request_reboot(RebootReason reason, uint64_t delay_us) {
  if (!ready()) return;
  const auto planned = g_sys.request_reboot(reason, g_clock.now_us(), delay_us);
  arm();
  announce(planned);
}

void request_factory_reset() {
  if (!ready()) return;
  const auto planned = g_sys.request_factory_reset(g_clock.now_us());
  arm();
  announce(planned);
}

const IClock& clock() { return g_clock; }

}  // namespace e4m::system
