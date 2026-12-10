#include <new>

#include "adapters.hpp"
#include "api_internal.hpp"
#include "e4m/api/api.hpp"
#include "e4m/api/start.hpp"
#include "e4m/bus.hpp"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "web_blob.hpp"

namespace e4m::api {
namespace detail {

Shared shared;

void lock_api() {
  if (shared.api_mutex != nullptr) xSemaphoreTake(shared.api_mutex, portMAX_DELAY);
}
void unlock_api() {
  if (shared.api_mutex != nullptr) xSemaphoreGive(shared.api_mutex);
}
void lock_settings() {
  if (shared.settings_lock != nullptr) shared.settings_lock(shared.settings_ctx);
}
void unlock_settings() {
  if (shared.settings_unlock != nullptr) {
    shared.settings_unlock(shared.settings_ctx);
  }
}

}  // namespace detail

namespace {

using namespace detail;

const char* const kTag = "api";

SystemControl g_system;  // stateless: forwards to system::request_*

// Everything the glue owns, in static storage (no heap after start).
struct Runtime {
  explicit Runtime(const Deps& d)
      : debug(d.debug),
        setup(*d.net),
        scan(*d.net),
        api(make_deps(d)) {}

  ApiDeps make_deps(const Deps& d) {
    const esp_app_desc_t* app = esp_app_get_description();
    return ApiDeps{clock,
                   *d.sessions,
                   *d.login_guard,
                   *d.crypto,
                   *d.random,
                   *d.settings,
                   setup,
                   scan,
                   d.logs != nullptr ? *d.logs : empty_logs,
                   debug,
                   g_system,
                   state,
                   commands,
                   d.ota,
                   &log,
                   BuildInfo{app->version, d.lang.empty() ? kWebLang : d.lang,
                             app->project_name},
                   &locks};
  }

  EspClock clock;
  RequestLocks locks;
  EspLog log;
  EmptyLogSource empty_logs;
  Snapshot snapshot;
  DebugControl debug;
  SetupAdapter setup;
  ScanAdapter scan;
  StateSource state;
  CommandSink commands;
  Api api;
};

Runtime* g_runtime = nullptr;

}  // namespace

bool start(const Deps& d) {
  if (g_runtime != nullptr) return true;
  if (d.settings == nullptr || d.net == nullptr || d.sessions == nullptr ||
      d.login_guard == nullptr || d.crypto == nullptr || d.random == nullptr) {
    ESP_LOGE(kTag, "missing dependencies");
    return false;
  }
  if (!bus::init()) return false;
  // Idempotent: the TCP/IP stack must exist before the server binds.
  if (esp_netif_init() != ESP_OK) return false;

  if (!shared.pack.open(kWebBlob, kWebBlobSize)) {
    ESP_LOGE(kTag, "embedded web assets are corrupt");
    return false;
  }

  alignas(Runtime) static unsigned char storage[sizeof(Runtime)];
  Runtime* rt = new (storage) Runtime(d);

  shared.snapshot = &rt->snapshot;
  shared.api = &rt->api;
  shared.sessions = d.sessions;
  shared.settings = d.settings;
  shared.settings_lock = d.guard.lock;
  shared.settings_unlock = d.guard.unlock;
  shared.settings_ctx = d.guard.ctx;
  shared.api_mutex = xSemaphoreCreateMutex();
  if (shared.api_mutex == nullptr) return false;

  lock_settings();
  const Limits limits = settings::limits_from(d.settings->unit());
  const bool display_f = d.settings->unit().display_f;
  const units::TzRule tz{d.settings->net().tz_offset_min,
                         static_cast<units::Dst>(d.settings->net().tz_dst)};
  const bool clock_12h = d.settings->net().clock_12h;
  unlock_settings();
  rt->snapshot.init(esp_app_get_description()->version, limits);
  rt->snapshot.set_display_f(display_f);
  rt->snapshot.set_tz(tz);
  rt->snapshot.set_clock_12h(clock_12h);
  rt->snapshot.set_setup(d.net->setup_active());
#ifdef E4M_BSEC2
  rt->snapshot.set_env_iaq(true);
#endif

  if (!sse_start(rt->clock)) return false;
  sse_set_log_source(d.logs);
  if (!subscribe_bus()) {
    ESP_LOGE(kTag, "bus subscribe failed");
    return false;
  }
  if (!http_start()) return false;
  g_runtime = rt;
  ESP_LOGI(kTag, "web server up on port 80, %u assets",
           static_cast<unsigned>(shared.pack.count()));
  return true;
}

ISystemControl& system_control() { return g_system; }

void mirror_debug(const DebugPatch& patch) {
  if (g_runtime != nullptr) g_runtime->debug.mirror(patch);
}

}  // namespace e4m::api
