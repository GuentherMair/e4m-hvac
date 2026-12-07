#include <cstring>
#include <optional>

#include "e4m/bus.hpp"
#include "e4m/ota/confirm_policy.hpp"
#include "e4m/ota/start.hpp"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace e4m::ota {
namespace {

const char* const kTag = "ota";

constexpr uint32_t kPostWaitMs = 10;
constexpr int64_t kConfirmPollUs = 1'000'000;

// Writes into the next update slot; the caller keeps one upload at a time.
class EspOtaWriter final : public IOtaWriter {
 public:
  bool begin(size_t total_size) override {
    abort();
    slot_ = esp_ota_get_next_update_partition(nullptr);
    if (slot_ == nullptr) {
      ESP_LOGE(kTag, "no update partition");
      return false;
    }
    if (total_size > slot_->size) {
      ESP_LOGE(kTag, "image %u B exceeds slot %u B",
               static_cast<unsigned>(total_size),
               static_cast<unsigned>(slot_->size));
      return false;
    }
    // Sequential: erase each 4 KB sector as its data arrives. A declared size
    // would erase the whole image up front and block httpd for seconds.
    const esp_err_t err =
        esp_ota_begin(slot_, OTA_WITH_SEQUENTIAL_WRITES, &handle_);
    if (err != ESP_OK) {
      handle_ = 0;
      return fail("begin", err);
    }
    ESP_LOGI(kTag, "writing slot %s @0x%x", slot_->label,
             static_cast<unsigned>(slot_->address));
    return true;
  }

  bool write(const uint8_t* data, size_t len) override {
    if (handle_ == 0) return false;
    const esp_err_t err = esp_ota_write(handle_, data, len);
    return err == ESP_OK ? true : fail("write", err);
  }

  bool end() override {
    if (handle_ == 0) return false;
    // esp_ota_end frees the handle whether or not the image verifies.
    const esp_ota_handle_t handle = handle_;
    handle_ = 0;
    esp_err_t err = esp_ota_end(handle);
    if (err != ESP_OK) return fail("verify", err);
    err = esp_ota_set_boot_partition(slot_);
    return err == ESP_OK ? true : fail("set boot partition", err);
  }

  void abort() override {
    if (handle_ == 0) return;
    esp_ota_abort(handle_);
    handle_ = 0;
  }

  size_t slot_size() const override {
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    return slot != nullptr ? slot->size : 0;
  }

 private:
  static bool fail(const char* what, esp_err_t err) {
    ESP_LOGE(kTag, "%s failed: %s", what, esp_err_to_name(err));
    return false;
  }

  const esp_partition_t* slot_ = nullptr;
  esp_ota_handle_t handle_ = 0;
};

class BusStateSink final : public IOtaStateSink {
 public:
  void on_ota_state(OtaState state, uint8_t percent) override {
    const OtaStateChanged evt{state, percent};
    if (!bus::post(SysEvent::OtaStateChanged, evt, kPostWaitMs)) {
      ESP_LOGW(kTag, "state event dropped");
    }
  }
};

EspOtaWriter g_writer;
BusStateSink g_sink;

bool g_started = false;
bool g_pending = false;

// ConfirmPolicy is single-owner: handlers (app loop), set_http_serving (any
// task) and the poll timer all go through g_mutex. Marking valid writes
// flash, so it runs in the timer callback, never in an event handler.
std::optional<ConfirmPolicy> g_policy;
StaticSemaphore_t g_mutex_storage;
SemaphoreHandle_t g_mutex = nullptr;
esp_timer_handle_t g_timer = nullptr;

uint64_t now_us() { return static_cast<uint64_t>(esp_timer_get_time()); }

void on_sys(void*, int32_t id, const void* data, size_t) {
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  switch (static_cast<SysEvent>(id)) {
    case SysEvent::SetupMode:
      if (data != nullptr) {
        g_policy->set_setup_mode(bus::payload_as<SetupMode>(data).active);
      }
      break;
    default:
      break;
  }
  xSemaphoreGive(g_mutex);
}

void on_net(void*, int32_t id, const void*, size_t) {
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  switch (static_cast<NetEvent>(id)) {
    case NetEvent::StaUp: g_policy->set_net_up(true); break;
    case NetEvent::StaDown: g_policy->set_net_up(false); break;
    case NetEvent::ApUp: g_policy->set_ap_up(true); break;
    case NetEvent::ApDown: g_policy->set_ap_up(false); break;
    default: break;
  }
  xSemaphoreGive(g_mutex);
}

void on_poll(void*) {
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  const ConfirmAction action = g_policy->tick(now_us());
  xSemaphoreGive(g_mutex);
  if (action != ConfirmAction::MarkValid) return;

  if (confirm_valid()) {
    ESP_LOGI(kTag, "running image confirmed valid");
    esp_timer_stop(g_timer);
    return;
  }
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  g_policy->mark_failed();
  xSemaphoreGive(g_mutex);
}

bool detect_pending_verify() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  if (running == nullptr ||
      esp_ota_get_state_partition(running, &state) != ESP_OK) {
    return false;
  }
  ESP_LOGI(kTag, "running slot %s, image state %d", running->label,
           static_cast<int>(state));
  return state == ESP_OTA_IMG_PENDING_VERIFY;
}

}  // namespace

bool start() {
  if (g_started) return true;

  g_pending = detect_pending_verify();
  if (g_pending) {
    ESP_LOGW(kTag, "pending verify: rolls back on reset until confirmed");
    g_mutex = xSemaphoreCreateMutexStatic(&g_mutex_storage);
    // Armed now: BootDone is a one-shot event and may be lost.
    g_policy.emplace(true, now_us());

    esp_timer_create_args_t args = {};
    args.callback = &on_poll;
    args.name = "ota_confirm";
    args.skip_unhandled_events = true;
    if (!bus::init() || esp_timer_create(&args, &g_timer) != ESP_OK ||
        !bus::subscribe(bus::Base::Sys, &on_sys, nullptr) ||
        !bus::subscribe(bus::Base::Net, &on_net, nullptr) ||
        esp_timer_start_periodic(g_timer, kConfirmPollUs) != ESP_OK) {
      ESP_LOGE(kTag, "confirm driver failed to start");
      return false;
    }
  }
  g_started = true;
  return true;
}

IOtaWriter& writer() { return g_writer; }

IOtaStateSink& state_sink() { return g_sink; }

std::string_view project_name() {
  const auto* desc = esp_app_get_description();
  return std::string_view(desc->project_name,
                          strnlen(desc->project_name,
                                  sizeof desc->project_name));
}

bool pending_verify() { return g_pending; }

void set_http_serving(bool serving) {
  if (!g_pending || g_mutex == nullptr) return;
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  g_policy->set_http_serving(serving);
  xSemaphoreGive(g_mutex);
}

bool confirm_valid() {
  const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "mark valid failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

}  // namespace e4m::ota
