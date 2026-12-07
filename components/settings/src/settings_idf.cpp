#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "e4m/bus.hpp"
#include "e4m/settings/start.hpp"
#include "e4m/settings/volatile_store.hpp"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace e4m::settings {
namespace {

const char* const kTag = "settings";

// Larger than any group blob; only read back to peek at a version byte.
constexpr size_t kMaxPeekBytes = 4096;
// A lost ConfigChanged means an owner keeps stale config: when the queue is
// full, wait for room (never on the app loop task, see bus::post_raw).
constexpr uint32_t kPostWaitMs = bus::kCriticalWaitMs;

const char* group_name(ConfigGroup g) {
  switch (g) {
    case ConfigGroup::Net: return "net";
    case ConfigGroup::Mqtt: return "mqtt";
    case ConfigGroup::Unit: return "unit";
    case ConfigGroup::Env: return "env";
    case ConfigGroup::Auth: return "auth";
  }
  return "?";
}

// One blob per key in namespace kNvsNamespace; NVS serialises calls itself.
class NvsStore final : public IStore {
 public:
  bool open() {
    const esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle_);
    if (err != ESP_OK) {
      ESP_LOGE(kTag, "nvs_open(%s) failed: %s", kNvsNamespace,
               esp_err_to_name(err));
      return false;
    }
    return true;
  }

  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    size_t size = 0;
    esp_err_t err = nvs_get_blob(handle_, key, nullptr, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) return false;
    if (err != ESP_OK) return fail("read", key, err);

    *len = size;
    if (size <= cap) {
      if (size == 0) return true;
      err = nvs_get_blob(handle_, key, buf, &size);
      return err == ESP_OK ? true : fail("read", key, err);
    }
    // Oversized: hand back the leading bytes so the caller can see a newer
    // version byte. NVS refuses partial blob reads, so go through a copy.
    if (size > kMaxPeekBytes) return true;
    auto* tmp = static_cast<uint8_t*>(std::malloc(size));
    if (tmp == nullptr) return true;
    if (nvs_get_blob(handle_, key, tmp, &size) == ESP_OK) {
      std::memcpy(buf, tmp, cap);
    }
    std::free(tmp);
    return true;
  }

  bool write(const char* key, const uint8_t* data, size_t len) override {
    esp_err_t err = nvs_set_blob(handle_, key, data, len);
    if (err == ESP_OK) err = nvs_commit(handle_);
    return err == ESP_OK ? true : fail("write", key, err);
  }

  bool erase_all() override {
    esp_err_t err = nvs_erase_all(handle_);
    if (err == ESP_OK) err = nvs_commit(handle_);
    return err == ESP_OK ? true : fail("erase", kNvsNamespace, err);
  }

 private:
  static bool fail(const char* what, const char* key, esp_err_t err) {
    ESP_LOGE(kTag, "nvs %s '%s' failed: %s", what, key, esp_err_to_name(err));
    return false;
  }

  nvs_handle_t handle_ = 0;
};

class BusSink final : public IChangeSink {
 public:
  void on_changed(ConfigGroup group) override {
    const ConfigChanged evt{group};
    if (!bus::post(SysEvent::ConfigChanged, evt, kPostWaitMs)) {
      ESP_LOGE(kTag, "ConfigChanged(%s) not delivered", group_name(group));
    }
  }
};

// Persistent state outside kNvsNamespace that a factory reset forgets too:
// BSEC state (sensors/src/bsec_state_store.cpp) and anything the Wi-Fi driver
// saved there before its storage was RAM only (older firmware).
constexpr const char* kExtraNamespaces[] = {"e4m_bsec", "nvs.net80211"};

bool erase_namespace(const char* name) {
  nvs_handle_t h = 0;
  esp_err_t err = nvs_open(name, NVS_READONLY, &h);
  if (err == ESP_ERR_NVS_NOT_FOUND) return true;  // never written
  if (err == ESP_OK) {
    nvs_close(h);
    err = nvs_open(name, NVS_READWRITE, &h);
  }
  if (err == ESP_OK) {
    err = nvs_erase_all(h);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
  }
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "erasing '%s' failed: %s", name, esp_err_to_name(err));
  }
  return err == ESP_OK;
}

NvsStore g_store;
BusSink g_sink;
Settings* g_settings = nullptr;
StaticSemaphore_t g_lock_storage;
SemaphoreHandle_t g_lock = nullptr;

bool init_nvs() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
      err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    // NVS is closed, so read the raw pages: a written "e4m" namespace item
    // (nsIndex 0, type U8, key at +8). Unknown counts as present.
    const auto holds_our_data = []() {
      constexpr size_t kPage = 4096, kEntries = 126, kEntry = 32;
      const esp_partition_t* part = esp_partition_find_first(
          ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, nullptr);
      if (part == nullptr) return true;
      char key[16] = {};
      std::memcpy(key, kNvsNamespace, std::strlen(kNvsNamespace));
      for (size_t page = 0; page + kPage <= part->size; page += kPage) {
        uint8_t table[32];
        if (esp_partition_read(part, page + 32, table, sizeof table) !=
            ESP_OK) {
          return true;
        }
        for (size_t i = 0; i < kEntries; ++i) {
          if (((table[i / 4] >> ((i % 4) * 2)) & 3) != 2) continue;  // written
          uint8_t item[kEntry];
          if (esp_partition_read(part, page + 64 + i * kEntry, item,
                                 sizeof item) != ESP_OK) {
            return true;
          }
          if (item[0] == 0 && item[1] == 0x01 &&
              std::memcmp(item + 8, key, sizeof key) == 0) {
            return true;
          }
        }
      }
      return false;
    };
    if (holds_our_data()) {
      ESP_LOGE(kTag,
               "NVS unusable (%s) but holds settings: not erasing; erase the "
               "flash by hand to recover",
               esp_err_to_name(err));
      return false;
    }
    ESP_LOGW(kTag, "NVS unusable (%s), no settings in it: erasing",
             esp_err_to_name(err));
    err = nvs_flash_erase();
    if (err == ESP_OK) err = nvs_flash_init();
  }
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "NVS init failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

void log_report(const Settings::LoadReport& report) {
  char line[128];
  size_t n = 0;
  for (const auto& g : report.groups) {
    n += static_cast<size_t>(std::snprintf(
        line + n, sizeof line - n, "%s%s=%s", n == 0 ? "" : " ",
        group_name(g.group), to_string(g.status)));
    if (n >= sizeof line) {
      n = sizeof line - 1;
      break;
    }
  }
  ESP_LOGI(kTag, "loaded: %s", line);
  for (const auto& g : report.groups) {
    if (is_fault(g.status)) {
      ESP_LOGW(kTag, "group %s: %s, using defaults", group_name(g.group),
               to_string(g.status));
    }
  }
}

}  // namespace

Settings* start(StartMode mode) {
  if (g_settings != nullptr) return g_settings;

  IStore* store = &g_store;
  if (mode == StartMode::VolatileDefaults) {
    // Safe mode: NVS is never written and only the admin record is read; a
    // failing init or open does not matter (the factory reset reaches it).
    if (!init_nvs() || !g_store.open()) {
      ESP_LOGW(kTag, "safe mode: NVS not usable, only a deep erase can fix it");
    }
    auto* vol = new (std::nothrow) VolatileStore(&g_store, AuthCodec::kKey);
    if (vol == nullptr || !bus::init()) return nullptr;
    store = vol;
    ESP_LOGW(kTag, "safe mode: defaults, changes are kept in RAM only");
  } else if (!init_nvs() || !g_store.open() || !bus::init()) {
    return nullptr;
  }
  g_lock = xSemaphoreCreateMutexStatic(&g_lock_storage);

  DeviceContext ctx;
  const esp_err_t err = esp_efuse_mac_get_default(ctx.mac.data());
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "reading the MAC failed: %s", esp_err_to_name(err));
    return nullptr;
  }

  auto* settings = new (std::nothrow) Settings(*store, &g_sink, ctx);
  if (settings == nullptr) {
    ESP_LOGE(kTag, "out of memory");
    return nullptr;
  }
  log_report(settings->load_all());
  g_settings = settings;
  return g_settings;
}

Settings* instance() { return g_settings; }

void lock() {
  if (g_lock != nullptr) xSemaphoreTake(g_lock, portMAX_DELAY);
}

void unlock() {
  if (g_lock != nullptr) xSemaphoreGive(g_lock);
}

IStore* store() { return g_settings != nullptr ? &g_store : nullptr; }

bool factory_reset() {
  if (g_settings == nullptr) return false;
  Guard guard;
  bool ok = g_settings->factory_reset();
  for (const char* name : kExtraNamespaces) ok = erase_namespace(name) && ok;
  return ok;
}

}  // namespace e4m::settings
