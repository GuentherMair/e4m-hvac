#include "bsec_state_store.hpp"

#ifdef E4M_BSEC2

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace e4m::sensors {

namespace {

constexpr const char* kTag = "sensors.state";
constexpr const char* kNamespace = "e4m_bsec";  // settings use "e4m"
constexpr const char* kKey = "state";

class Handle {
 public:
  explicit Handle(nvs_open_mode_t mode) {
    err_ = nvs_open(kNamespace, mode, &h_);
    // The settings glue normally brings NVS up first; a repeat init of an
    // already initialised partition is a no-op, anything else is not ours.
    if (err_ == ESP_ERR_NVS_NOT_INITIALIZED && nvs_flash_init() == ESP_OK) {
      err_ = nvs_open(kNamespace, mode, &h_);
    }
  }
  ~Handle() {
    if (err_ == ESP_OK) nvs_close(h_);
  }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  bool ok() const { return err_ == ESP_OK; }
  esp_err_t error() const { return err_; }
  nvs_handle_t get() const { return h_; }

 private:
  nvs_handle_t h_ = 0;
  esp_err_t err_ = ESP_FAIL;
};

}  // namespace

size_t BsecStateStore::load(uint8_t* buf, size_t cap) {
  Handle h(NVS_READONLY);
  if (!h.ok()) {
    if (h.error() != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGW(kTag, "nvs_open: %s", esp_err_to_name(h.error()));
    }
    return 0;
  }
  size_t len = cap;
  const esp_err_t err = nvs_get_blob(h.get(), kKey, buf, &len);
  if (err == ESP_OK) return len;
  if (err != ESP_ERR_NVS_NOT_FOUND) {
    ESP_LOGW(kTag, "nvs_get_blob: %s", esp_err_to_name(err));
  }
  return 0;
}

bool BsecStateStore::save(const uint8_t* buf, size_t len) {
  Handle h(NVS_READWRITE);
  if (!h.ok()) {
    ESP_LOGE(kTag, "nvs_open: %s", esp_err_to_name(h.error()));
    return false;
  }
  esp_err_t err = nvs_set_blob(h.get(), kKey, buf, len);
  if (err == ESP_OK) err = nvs_commit(h.get());
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "state save: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

void BsecStateStore::erase() {
  Handle h(NVS_READWRITE);
  if (!h.ok()) return;
  if (nvs_erase_key(h.get(), kKey) == ESP_OK) nvs_commit(h.get());
}

}  // namespace e4m::sensors

#endif
