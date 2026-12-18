#include <cstdio>
#include <cstring>
#include <ctime>

#include "e4m/board.hpp"
#include "e4m/bus.hpp"
#include "e4m/product_events.hpp"
#include "e4m/outdoor/lifecycle.hpp"
#include "e4m/outdoor/poll.hpp"
#include "e4m/outdoor/start.hpp"
#include "e4m/outdoor/temperature.hpp"
#include "e4m/product_rtos.hpp"
#include "e4m/units/local_time.hpp"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace e4m::outdoor {

namespace {

constexpr const char* kTag = "outdoor";

constexpr uint32_t kPostWaitMs = 20;
constexpr int kTimeoutMs = 8000;
constexpr uint32_t kWaitRetryS = 10;  // no address or clock yet

struct Runtime {
  Deps deps;
  RestConfig cfg;  // the task is its only user
  Lifecycle life;
  // Given on every config change; static, so a late give is always safe.
  StaticSemaphore_t wake_storage;
  SemaphoreHandle_t wake = nullptr;
  bool started = false;
};

Runtime g;
// The reply of the request in flight; the task is its only user.
char g_body[kMaxPayload + 1];

uint64_t now_us() { return static_cast<uint64_t>(esp_timer_get_time()); }

bool sta_has_ip() {
  esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t ip{};
  return sta != nullptr && esp_netif_get_ip_info(sta, &ip) == ESP_OK &&
         ip.ip.addr != 0;
}

bool is_https(const char* url) { return std::strncmp(url, "https://", 8) == 0; }

void task_main(void*);

// The task exists only while the REST source is wanted (see Lifecycle).
void spawn_task() {
  if (xTaskCreate(task_main, "outdoor", rtos::kStackOutdoor, nullptr,
                  rtos::kPrioOutdoor, nullptr) != pdPASS) {
    g.life.create_failed();
    ESP_LOGW(kTag, "task creation failed");
  }
}

// ---- bus side: wake the task, or create it, and return ----------------------

void on_sys(void*, int32_t id, const void* data, size_t size) {
  if (static_cast<SysEvent>(id) != SysEvent::ConfigChanged) return;
  ConfigChanged c;
  if (!data || size != sizeof c) return;
  std::memcpy(&c, data, sizeof c);
  // The unit is in the unit group, everything else in env.
  if (c.group != kEnvGroup && c.group != kUnitGroup) return;
  // Token first: a task about to exit finds it and stays.
  xSemaphoreGive(g.wake);
  if (g.life.want_task()) spawn_task();
}

// ---- one request -------------------------------------------------------------

struct Body {
  size_t len = 0;
  bool overflow = false;
};

esp_err_t on_http(esp_http_client_event_t* e) {
  if (e->event_id != HTTP_EVENT_ON_DATA || e->data_len <= 0) return ESP_OK;
  // Redirect pages are not the reply: only a 200 body is kept.
  if (esp_http_client_get_status_code(e->client) != 200) return ESP_OK;
  auto* b = static_cast<Body*>(e->user_data);
  const size_t n = static_cast<size_t>(e->data_len);
  if (n > kMaxPayload - b->len) {
    b->overflow = true;
    return ESP_OK;
  }
  std::memcpy(g_body + b->len, e->data, n);
  b->len += n;
  return ESP_OK;
}

enum class Fetch : uint8_t { Ok, Transport, Status, TooLarge };

struct FetchResult {
  Fetch kind = Fetch::Transport;
  esp_err_t err = ESP_OK;
  int status = 0;
  size_t len = 0;
};

FetchResult fetch(const char* url) {
  Body body;
  esp_http_client_config_t c = {};
  c.url = url;
  c.method = HTTP_METHOD_GET;
  c.timeout_ms = kTimeoutMs;
  c.buffer_size = 1024;
  c.buffer_size_tx = 512;
  c.max_redirection_count = 3;
  c.user_agent = "e4m-hvac";
  c.keep_alive_enable = false;
  c.event_handler = &on_http;
  c.user_data = &body;
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
  c.crt_bundle_attach = esp_crt_bundle_attach;
#endif
  FetchResult r;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (h == nullptr) {
    r.err = ESP_ERR_NO_MEM;
    return r;
  }
  esp_http_client_set_header(h, "Accept", "application/json");
  r.err = esp_http_client_perform(h);
  r.status = esp_http_client_get_status_code(h);
  esp_http_client_cleanup(h);
  r.len = body.len;
  if (r.err != ESP_OK) {
    r.kind = Fetch::Transport;
  } else if (r.status != 200) {
    r.kind = Fetch::Status;
  } else if (body.overflow) {
    r.kind = Fetch::TooLarge;
  } else {
    r.kind = Fetch::Ok;
  }
  return r;
}

// ---- task -------------------------------------------------------------------

enum class Health : uint8_t { Unknown, Good, Bad };

// Logs changes of state and every failure reason; never the URL or the body.
void report(Health& health, const FetchResult& f, const Parse* p, bool posted) {
  const bool ok = f.kind == Fetch::Ok && p != nullptr &&
                  p->error == ParseError::None;
  if (ok) {
    if (health != Health::Good) {
      ESP_LOGI(kTag, "outdoor %.1f C from REST, stack high-water %u B free, "
               "min free heap %u B",
               static_cast<double>(p->value_c),
               static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
               static_cast<unsigned>(esp_get_minimum_free_heap_size()));
    }
    if (!posted) ESP_LOGW(kTag, "event bus full, outdoor value dropped");
    health = Health::Good;
    return;
  }
  health = Health::Bad;
  switch (f.kind) {
    case Fetch::Transport:
      ESP_LOGW(kTag, "request failed: %s", esp_err_to_name(f.err));
      break;
    case Fetch::Status:
      ESP_LOGW(kTag, "request answered with HTTP %d", f.status);
      break;
    case Fetch::TooLarge:
      ESP_LOGW(kTag, "reply larger than %u bytes",
               static_cast<unsigned>(kMaxPayload));
      break;
    case Fetch::Ok:
      ESP_LOGW(kTag, "reply not usable: %s", error_text(p->error));
      break;
  }
}

// One request and its outcome; true = a value was taken.
bool poll_once(Health& health) {
  const FetchResult f = fetch(g.cfg.url);
  Parse p;
  bool posted = true;
  if (f.kind == Fetch::Ok) {
    p = parse_temperature(std::string_view(g_body, f.len), g.cfg.path,
                          g.cfg.fahrenheit);
    if (p.error == ParseError::None) {
      posted = bus::post(CmdEvent::OutdoorTemp,
                         OutdoorTempCmd{OutdoorSource::Rest, p.value_c},
                         kPostWaitMs);
    }
  }
  report(health, f, f.kind == Fetch::Ok ? &p : nullptr, posted);
  return f.kind == Fetch::Ok && p.error == ParseError::None;
}

void load_config() {
  RestConfig c;
  if (!g.deps.config || !g.deps.config(g.deps.ctx, &c)) return;
  c.url[kMaxUrl] = '\0';
  c.path[kMaxPath] = '\0';
  g.cfg = c;
}

// Milliseconds until `due_us`, rounded up; 0 when it has passed.
uint32_t ms_until(uint64_t due_us, uint64_t now, uint32_t cap_ms) {
  if (due_us <= now) return 0;
  const uint64_t left = due_us - now;
  if (left >= uint64_t{cap_ms} * 1000) return cap_ms;
  return static_cast<uint32_t>((left + 999) / 1000);
}

void task_main(void*) {
  load_config();
  uint32_t failures = 0;
  uint64_t due_us = now_us();
  Health health = Health::Unknown;
  bool waiting_logged = false;
  for (;;) {
    bool changed = false;
    if (g.cfg.active) {
      const TickType_t wait = pdMS_TO_TICKS(ms_until(due_us, now_us(), 60000));
      changed = xSemaphoreTake(g.wake, wait) == pdTRUE;
    } else {
      const auto take = [] { return xSemaphoreTake(g.wake, 0) == pdTRUE; };
      if (g.life.retire(take)) {
        ESP_LOGI(kTag, "REST source off, task ends");
        vTaskDelete(nullptr);
      }
      changed = true;  // a change slipped in while retiring
    }
    if (changed) {
      load_config();
      failures = 0;
      health = Health::Unknown;
      due_us = now_us();
    }
    if (!g.cfg.active || now_us() < due_us) continue;

    if (!sta_has_ip()) {
      due_us = now_us() + uint64_t{kWaitRetryS} * 1000000u;
      continue;
    }
    // Certificates are checked against the date: wait for the clock.
    if (is_https(g.cfg.url) &&
        !units::clock_valid(static_cast<int64_t>(std::time(nullptr)))) {
      if (!waiting_logged) {
        ESP_LOGI(kTag, "https needs the clock, waiting for the time server");
        waiting_logged = true;
      }
      due_us = now_us() + uint64_t{kWaitRetryS} * 1000000u;
      continue;
    }
    failures = poll_once(health) ? 0 : failures + 1;
    due_us = now_us() +
             uint64_t{poll_delay_s(g.cfg.interval_s, failures)} * 1000000u;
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
  g.wake = xSemaphoreCreateBinaryStatic(&g.wake_storage);
  if (!bus::subscribe(bus::Base::Sys, on_sys, nullptr)) {
    ESP_LOGE(kTag, "bus subscribe failed");
    return false;
  }
  g.started = true;
  // No REST source, no task: a later config change creates it.
  RestConfig cfg;
  if (deps.config && deps.config(deps.ctx, &cfg) && cfg.active &&
      g.life.want_task()) {
    spawn_task();
  }
  return true;
}

}  // namespace e4m::outdoor
