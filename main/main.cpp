#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <optional>

#include "e4m/api/log_source.hpp"
#include "e4m/api/start.hpp"
#include "e4m/auth/lockout.hpp"
#include "e4m/auth/session.hpp"
#include "e4m/auth/start.hpp"
#include "e4m/board.hpp"
#include "e4m/bus.hpp"
#include "e4m/bus_capacity.hpp"
#include "e4m/bus_stats.hpp"
#include "e4m/hvac/start.hpp"
#include "e4m/logbus/start.hpp"
#include "e4m/mqtt_bridge/start.hpp"
#include "e4m/net/start.hpp"
#include "e4m/ota/start.hpp"
#include "e4m/outdoor/start.hpp"
#include "e4m/product.hpp"
#include "e4m/product_api/start.hpp"
#include "e4m/sensors/probe.hpp"
#include "e4m/sensors/start.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/settings/start.hpp"
#include "e4m/status_led/start.hpp"
#include "e4m/system/periodic.hpp"
#include "e4m/system/start.hpp"
#include "e4m/ui_button/start.hpp"
#include "e4m/units/local_time.hpp"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_event.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Wires the components together; the order below is part of the design
// (docs/spec/toolchain.md "Boot order"). main owns no logic of its own.
namespace {

using namespace e4m;

const char* const kTag = "main";

constexpr uint64_t kFirstHealthMs = 15 * 1000;
constexpr uint64_t kHealthEveryMs = 60 * 1000;
// The main task wakes at least this often: drop warnings, BootDone retry.
constexpr uint32_t kMaxWaitMs = 1000;
constexpr uint64_t kDropWarnEveryMs = 1000;
constexpr int kBootDoneTries = 20;
constexpr uint32_t kBootDoneGapMs = 50;

// ---- boot banner ------------------------------------------------------------

const char* reset_reason_name(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external pin";
    case ESP_RST_SW: return "software (esp_restart)";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "SDIO";
    case ESP_RST_USB: return "USB peripheral";
    case ESP_RST_JTAG: return "JTAG";
    case ESP_RST_EFUSE: return "eFuse error";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "CPU lockup";
    default: return "unknown";
  }
}

const char* ota_state_name(esp_ota_img_states_t state) {
  switch (state) {
    case ESP_OTA_IMG_NEW: return "new";
    case ESP_OTA_IMG_PENDING_VERIFY: return "pending-verify";
    case ESP_OTA_IMG_VALID: return "valid";
    case ESP_OTA_IMG_INVALID: return "invalid";
    case ESP_OTA_IMG_ABORTED: return "aborted";
    case ESP_OTA_IMG_UNDEFINED: return "undefined";
    default: return "?";
  }
}

void log_heap(const char* what) {
  ESP_LOGI(kTag, "%s: free heap %" PRIu32 " B, min ever %" PRIu32
                 " B, largest block %u B",
           what, esp_get_free_heap_size(), esp_get_minimum_free_heap_size(),
           static_cast<unsigned>(
               heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

void log_banner() {
  const esp_app_desc_t* app = esp_app_get_description();
  ESP_LOGI(kTag, "%s %s (built %s %s, IDF %s)", app->project_name,
           app->version, app->date, app->time, app->idf_ver);
  ESP_LOGI(kTag, "reset reason: %s", reset_reason_name(esp_reset_reason()));

  esp_chip_info_t chip;
  esp_chip_info(&chip);
  uint32_t flash_bytes = 0;
  esp_flash_get_size(nullptr, &flash_bytes);
  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  ESP_LOGI(kTag, "chip: %d cores rev v%d.%d, flash %" PRIu32 " MB, PSRAM %u B",
           chip.cores, chip.revision / 100, chip.revision % 100,
           flash_bytes / (1024 * 1024),
           static_cast<unsigned>(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)));
  ESP_LOGI(kTag, "mac: %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2],
           mac[3], mac[4], mac[5]);
  ESP_LOGI(kTag, "pins: hvac rx=%d tx=%d, i2c sda=%d scl=%d, led=%d, btn=%d",
           board::kHvacRxPin, board::kHvacTxPin, board::kI2cSdaPin,
           board::kI2cSclPin, product::kLedPin, product::kButtonPin);

  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  esp_ota_get_state_partition(running, &state);
  ESP_LOGI(kTag, "running slot %s @0x%" PRIx32 " (%s)", running->label,
           running->address, ota_state_name(state));
}

// ---- settings snapshots for the owner tasks ---------------------------
// Each runs on its caller's task, holds the settings lock and copies out.

struct LedInputs {
  bool led_enabled = true;
  bool wifi_expected = true;
  bool mqtt_expected = false;
};

LedInputs read_led_inputs() {
  LedInputs in;
  settings::Settings* s = settings::instance();
  if (s == nullptr) return in;
  settings::Guard guard;
  in.led_enabled = s->unit().led_enabled;
  in.wifi_expected = !s->net().ssid.empty();
  in.mqtt_expected = !s->mqtt().host.empty();
  return in;
}

bool read_hvac_config(void*, hvac::Config* out) {
  settings::Settings* s = settings::instance();
  if (s == nullptr) return false;
  settings::Guard guard;
  out->limits = settings::limits_from(s->unit());
  out->remote_timeout_s = s->unit().remote_temp_timeout_s;
  return true;
}

bool read_env_config(void*, sensors::EnvSettingsView* out) {
  settings::Settings* s = settings::instance();
  if (s == nullptr) return false;
  settings::Guard guard;
  out->temp_offset_c = s->env().temp_offset_c;
  out->altitude_m = static_cast<float>(s->env().altitude_m);
  out->demand = sensors::demand_from(s->env());
  out->tz = units::TzRule{s->net().tz_offset_min,
                          static_cast<units::Dst>(s->net().tz_dst)};
  return true;
}

static_assert(outdoor::kMaxUrl == settings::kUrlMax);
static_assert(outdoor::kMaxPath == settings::kJsonPathMax);

bool read_outdoor_config(void*, outdoor::RestConfig* out) {
  settings::Settings* s = settings::instance();
  if (s == nullptr) return false;
  settings::Guard guard;
  const settings::EnvSettings& e = s->env();
  *out = outdoor::RestConfig{};
  out->active = e.out_src == OutdoorSource::Rest && !e.out_url.empty();
  std::snprintf(out->url, sizeof out->url, "%.*s",
                static_cast<int>(e.out_url.view().size()),
                e.out_url.view().data());
  std::snprintf(out->path, sizeof out->path, "%.*s",
                static_cast<int>(e.out_path.view().size()),
                e.out_path.view().data());
  out->interval_s = static_cast<uint32_t>(e.out_poll_min) * 60u;
  out->fahrenheit = s->unit().display_f;
  return true;
}

// ---- debug switches (runtime only) ---------------------------------------
// REST and MQTT both land here; the merged flags feed every consumer.

std::atomic<bool> g_mqtt_log{false};
std::atomic<bool> g_packets{false};
bool g_safe_mode = false;  // set once in start_all(), before any handler

void rest_debug(void*, const api::DebugPatch& p) {
  if (p.mqtt_log) g_mqtt_log.store(*p.mqtt_log);
  if (p.trace) g_packets.store(*p.trace);
  if (p.log_level) {
    logbus::set_level(static_cast<logbus::Level>(*p.log_level));
  }
  hvac::set_debug_packets(g_packets.load());
  mqtt_bridge::set_debug_flags(g_mqtt_log.load(), g_packets.load());
}

void mqtt_debug(void*, std::optional<bool> mqtt_log,
                std::optional<bool> packets) {
  if (mqtt_log) g_mqtt_log.store(*mqtt_log);
  if (packets) g_packets.store(*packets);
  hvac::set_debug_packets(g_packets.load());
  api::DebugPatch mirror;
  mirror.mqtt_log = mqtt_log;
  mirror.trace = packets;
  api::mirror_debug(mirror);
}

// Forwards log lines to B/debug/log while debug.mqtt_log is on. Runs under
// the logbus lock: no blocking, no logging.
class MqttLogSink final : public logbus::ILogSink {
 public:
  void on_line(const logbus::Entry& entry) override {
    if (mqtt_bridge::debug_log_enabled()) {
      mqtt_bridge::debug_log_line(entry.text);
    }
  }
};

// Audit lines of the OTA upload go to the log (redacted by logbus).
class OtaLog final : public api::ILog {
 public:
  void line(api::LogLevel level, std::string_view text) override {
    const int n = static_cast<int>(text.size());
    if (level == api::LogLevel::Error) {
      ESP_LOGE("ota", "%.*s", n, text.data());
    } else if (level == api::LogLevel::Warn) {
      ESP_LOGW("ota", "%.*s", n, text.data());
    } else {
      ESP_LOGI("ota", "%.*s", n, text.data());
    }
  }
};

void lock_logbus(void*) { logbus::lock(); }
void unlock_logbus(void*) { logbus::unlock(); }

// ---- bus handlers: record and wake the main task ----------------------------

TaskHandle_t g_main_task = nullptr;
std::atomic<uint32_t> g_dirty_groups{0};  // bit per ConfigGroup

portMUX_TYPE g_env_mux = portMUX_INITIALIZER_UNLOCKED;
EnvReading g_env;  // under g_env_mux
bool g_env_seen = false;
bool g_env_present = false;
SensorKind g_env_kind = SensorKind::None;

void on_sys(void*, int32_t id, const void* data, size_t size) {
  if (static_cast<SysEvent>(id) != SysEvent::ConfigChanged ||
      data == nullptr || size != sizeof(ConfigChanged)) {
    return;
  }
  const ConfigGroup group = bus::payload_as<ConfigChanged>(data).group;
  g_dirty_groups.fetch_or(1u << static_cast<unsigned>(group));
  xTaskNotifyGive(g_main_task);
}

// The status LED shows a missing heat pump link.
void on_hvac(void*, int32_t id, const void* data, size_t size) {
  if (static_cast<HvacEvent>(id) == HvacEvent::Link && data != nullptr &&
      size == sizeof(HvacLink)) {
    status_led::set_product_link(bus::payload_as<HvacLink>(data).connected);
  }
}

void on_sensor(void*, int32_t id, const void* data, size_t size) {
  if (data == nullptr) return;
  portENTER_CRITICAL(&g_env_mux);
  if (static_cast<SensorEvent>(id) == SensorEvent::Reading &&
      size == sizeof(SensorReading)) {
    g_env = bus::payload_as<SensorReading>(data).reading;
    g_env_seen = true;
  } else if (static_cast<SensorEvent>(id) == SensorEvent::Present &&
             size == sizeof(SensorPresent)) {
    g_env_present = bus::payload_as<SensorPresent>(data).present;
    g_env_kind = bus::payload_as<SensorPresent>(data).kind;
  }
  portEXIT_CRITICAL(&g_env_mux);
}

// ---- start sequence ---------------------------------------------------------

[[noreturn]] void halt(const char* what) {
  ESP_LOGE(kTag, "%s failed, rebooting in 5 s", what);
  vTaskDelay(pdMS_TO_TICKS(5000));
  esp_restart();
}

// A failed mandatory component must not leave a half-started device: restart
// and let the next boot (or the rollback of a pending image) sort it out.
// Three such boots in a row start SAFE MODE (system/boot_guard.hpp), where
// nothing halts any more: the device stays reachable for setup and OTA.
void require(bool ok, const char* what) {
  if (ok) {
    ESP_LOGI(kTag, "started %s, free heap %u B", what,
             static_cast<unsigned>(esp_get_free_heap_size()));
    return;
  }
  if (g_safe_mode) {
    ESP_LOGE(kTag, "%s failed, continuing in safe mode", what);
    return;
  }
  halt(what);
}

// Never halts: a boot must not depend on these (the button, the LED, the
// sensor and MQTT are all dispensable; the setup AP and OTA are not).
void optional(bool ok, const char* what) {
  if (ok) {
    ESP_LOGI(kTag, "started %s, free heap %u B", what,
             static_cast<unsigned>(esp_get_free_heap_size()));
  } else {
    ESP_LOGE(kTag, "%s failed to start, continuing without it", what);
  }
}

bool g_boot_done_posted = false;

// One-shot and late subscribers depend on it: retry until the queue accepts.
bool post_boot_done() {
  for (int i = 0; i < kBootDoneTries; ++i) {
    if (bus::post(SysEvent::BootDone, bus::kCriticalWaitMs)) return true;
    vTaskDelay(pdMS_TO_TICKS(kBootDoneGapMs));
  }
  return false;
}

// Loud, but never halts: a halt here would stop a pending image from being
// confirmed (tools/check.sh keeps the worst case below the capacity).
void check_bus_headroom() {
  const bus::Stats st = bus::stats();
  const bus::Headroom h =
      bus::headroom(st.subscribers_used, st.subscribers_capacity);
  if (h == bus::Headroom::Ok) {
    ESP_LOGI(kTag, "bus: %u of %u subscriber slots used (headroom %u)",
             static_cast<unsigned>(st.subscribers_used),
             static_cast<unsigned>(st.subscribers_capacity),
             static_cast<unsigned>(st.subscribers_capacity -
                                   st.subscribers_used));
    return;
  }
  ESP_LOGE(kTag,
           "BUS SUBSCRIBER TABLE %s: %u of %u used, minimum headroom is %u. "
           "Raise kSubscriberCapacity (components/app_events).",
           h == bus::Headroom::Full ? "FULL" : "NEARLY FULL",
           static_cast<unsigned>(st.subscribers_used),
           static_cast<unsigned>(st.subscribers_capacity),
           static_cast<unsigned>(bus::kMinSubscriberHeadroom));
  status_led::set_fault(true);
}

void start_all() {
  logbus::LogBus* logs = logbus::start();
  require(logs != nullptr, "logbus");
  static MqttLogSink mqtt_log_sink;
  {
    logbus::Guard guard;
    logs->add_sink(&mqtt_log_sink);
  }
  log_banner();

  require(bus::init(), "event bus");
  // esp_http_server posts to the default loop, which net would create later.
  const esp_err_t loop = esp_event_loop_create_default();
  require(loop == ESP_OK || loop == ESP_ERR_INVALID_STATE, "default loop");

  // Counts this boot as unproven; three in a row select safe mode.
  g_safe_mode = system::begin_boot() == system::BootMode::Safe;
  if (!g_safe_mode) sensors::log_build_probe();

  g_main_task = xTaskGetCurrentTaskHandle();
  require(bus::subscribe(bus::Base::Sys, &on_sys, nullptr) &&
              bus::subscribe(bus::base_of<HvacEvent>(), &on_hvac, nullptr) &&
              bus::subscribe(bus::base_of<SensorEvent>(), &on_sensor, nullptr),
          "main subscriptions");

  // The reset coordinator and the button first: they only need the bus, and
  // a long press must work whatever else fails below.
  require(system::start(), "system");
  optional(ui_button::start(), "ui_button");

  settings::Settings* cfg = settings::start(
      g_safe_mode ? settings::StartMode::VolatileDefaults
                  : settings::StartMode::Persistent);
  require(cfg != nullptr, "settings");
  // Before net: a pending-verify image is confirmed from net/http events.
  require(ota::start(), "ota");

  const LedInputs led = read_led_inputs();
  status_led::Deps led_deps;
  led_deps.led_enabled = led.led_enabled;
  led_deps.wifi_expected = led.wifi_expected;
  led_deps.mqtt_expected = led.mqtt_expected;
  optional(status_led::start(led_deps), "status_led");
  if (g_safe_mode) status_led::set_fault(true);

  if (!g_safe_mode) {
    // The product cores run without any network.
    hvac::Deps hvac_deps;
    hvac_deps.config = &read_hvac_config;
    require(hvac::start(hvac_deps), "hvac");
    sensors::Deps sensor_deps;
    sensor_deps.env = &read_env_config;
    optional(sensors::start(sensor_deps), "sensors");
    outdoor::Deps outdoor_deps;
    outdoor_deps.config = &read_outdoor_config;
    optional(outdoor::start(outdoor_deps), "outdoor");
  }

  // One lock for everybody: the settings mutex. Without settings (a failed
  // safe-mode start) nothing below can run; the button still works.
  if (cfg != nullptr) {
    const net::SettingsGuard& guard = net::default_settings_guard();

    static auth::SessionTable sessions(auth::random());
    static auth::LoginGuard login_guard;
    static OtaLog ota_log;
    static api::OtaUpload upload(ota::writer(), ota::state_sink(),
                                 system::clock(), api::system_control(),
                                 &ota_log, ota::project_name(),
                                 ota::chip_id());
    static api::BusLogSource<logbus::LogBus> log_source(
        *logs, api::LogGuard{nullptr, &lock_logbus, &unlock_logbus});

    api::Deps api_deps;
    api_deps.settings = cfg;
    api_deps.guard = guard;
    api_deps.net = net::control();
    api_deps.sessions = &sessions;
    api_deps.login_guard = &login_guard;
    api_deps.crypto = &auth::crypto();
    api_deps.random = &auth::random();
    api_deps.logs = &log_source;
    api_deps.ota = &upload;
    api_deps.product = &api::product_api(*cfg);
    api_deps.debug.apply = &rest_debug;
    require(api::start(api_deps), "api");
    ota::set_http_serving(true);

    if (!g_safe_mode) {
      mqtt_link::Deps mqtt_deps;
      mqtt_deps.settings = cfg;
      mqtt_deps.guard = guard;
      mqtt_deps.debug.apply = &mqtt_debug;
      optional(mqtt_bridge::start(mqtt_deps), "mqtt_bridge");
    }

    // Last: its first events (AP up, setup mode) must reach every subscriber.
    net::Deps net_deps;
    net_deps.settings = cfg;
    net_deps.guard = guard;
    require(net::start(net_deps), "net");
  }

  check_bus_headroom();
  g_boot_done_posted = post_boot_done();
  if (!g_boot_done_posted) {
    ESP_LOGE(kTag, "BootDone not accepted, retrying from the main loop");
  }
  system::boot_done();
  log_heap("boot done");
}

// ---- health report ----------------------------------------------------------

void log_stacks() {
  // nullptr is the calling task; a name that is not running is skipped.
  const char* const names[] = {"main", "app_evt", "hvac", "sensors", "net",
                               "net_dns", "outdoor", "httpd", "api_sse", "mqtt_br",
                               "mqtt_task", "ui_btn", "esp_timer", "sys_evt",
                               "tiT", "wifi"};
  char line[256];
  size_t n = 0;
  for (const char* name : names) {
    const bool self = name == names[0];
    TaskHandle_t task = self ? nullptr : xTaskGetHandle(name);
    if (!self && task == nullptr) continue;
    const unsigned left =
        static_cast<unsigned>(uxTaskGetStackHighWaterMark(task));
    n += static_cast<size_t>(std::snprintf(line + n, sizeof line - n, "%s%s=%u",
                                           n == 0 ? "" : " ", name, left));
    if (n >= sizeof line) break;
  }
  ESP_LOGI(kTag, "stack never used (B): %s", line);
}

struct IdleSample {
  uint32_t runtime[2] = {};  // FreeRTOS counters are 32 bit: diff mod 2^32
  uint64_t wall_us = 0;
};

// Share of the interval the idle tasks ran (100 = nothing to do).
void log_cpu(IdleSample& last) {
  IdleSample now;
  now.wall_us = static_cast<uint64_t>(esp_timer_get_time());
  const char* names[2] = {"IDLE0", "IDLE1"};
  for (int c = 0; c < 2; ++c) {
    TaskHandle_t t = xTaskGetHandle(names[c]);
    if (t == nullptr) return;
    TaskStatus_t st;
    vTaskGetInfo(t, &st, pdFALSE, eRunning);
    now.runtime[c] = static_cast<uint32_t>(st.ulRunTimeCounter);
  }
  const uint64_t wall = now.wall_us - last.wall_us;
  if (last.wall_us != 0 && wall != 0) {
    ESP_LOGI(kTag, "cpu idle: core0 %u %%, core1 %u %% (over %u ms)",
             static_cast<unsigned>(
                 uint64_t{now.runtime[0] - last.runtime[0]} * 100 / wall),
             static_cast<unsigned>(
                 uint64_t{now.runtime[1] - last.runtime[1]} * 100 / wall),
             static_cast<unsigned>(wall / 1000));
  }
  last = now;
}

void log_env() {
  EnvReading r;
  bool seen, present;
  SensorKind kind;
  portENTER_CRITICAL(&g_env_mux);
  r = g_env;
  seen = g_env_seen;
  present = g_env_present;
  kind = g_env_kind;
  portEXIT_CRITICAL(&g_env_mux);
  if (!seen) {
    ESP_LOGI(kTag, "env: sensor %s (kind %u), no reading yet",
             present ? "present" : "absent", static_cast<unsigned>(kind));
    return;
  }
  const uint64_t now_us = static_cast<uint64_t>(esp_timer_get_time());
  const uint64_t age_s = now_us > r.at_us ? (now_us - r.at_us) / 1000000ull : 0;
  ESP_LOGI(kTag,
           "env: T %.1f C, RH %.1f %%, p %.1f hPa, dew %.1f C, "
           "abs %.1f g/m3, valid %d, age %u s",
           static_cast<double>(r.t_c), static_cast<double>(r.rh_pct),
           static_cast<double>(r.p_pa / 100.0f),
           static_cast<double>(r.dew_point_c),
           static_cast<double>(r.abs_humidity_gm3), r.valid_climate ? 1 : 0,
           static_cast<unsigned>(age_s));
}

void log_health(IdleSample& idle) {
  ESP_LOGI(kTag, "health: uptime %" PRId64 " s",
           esp_timer_get_time() / 1000000);
  log_heap("health");
  const bus::Stats st = bus::stats();
  ESP_LOGI(kTag,
           "bus: posted %u, dropped %u, coalesced %u, slowest handler %u us, "
           "subscribers %u/%u, queue peak %u, payload peak %u B",
           static_cast<unsigned>(st.posted), static_cast<unsigned>(st.dropped),
           static_cast<unsigned>(st.coalesced),
           static_cast<unsigned>(st.slowest_handler_us),
           static_cast<unsigned>(st.subscribers_used),
           static_cast<unsigned>(st.subscribers_capacity),
           static_cast<unsigned>(st.queue_peak),
           static_cast<unsigned>(st.payload_peak_bytes));
  if (bus::headroom(st.subscribers_used, st.subscribers_capacity) !=
      bus::Headroom::Ok) {
    ESP_LOGE(kTag, "bus: subscriber table nearly full");
  }
  log_stacks();
  log_cpu(idle);
  log_env();
}

// Re-reads what the LED needs after a unit, net or mqtt change.
void apply_config_changes() {
  const uint32_t dirty = g_dirty_groups.exchange(0);
  constexpr uint32_t kLedGroups =
      (1u << static_cast<unsigned>(kUnitGroup)) |
      (1u << static_cast<unsigned>(ConfigGroup::Net)) |
      (1u << static_cast<unsigned>(ConfigGroup::Mqtt));
  if ((dirty & kLedGroups) == 0) return;
  const LedInputs in = read_led_inputs();
  status_led::set_enabled(in.led_enabled);
  status_led::set_expected(in.wifi_expected, in.mqtt_expected);
}

// The bus never logs on its post path: drops are counted there and
// reported here, at most once a second.
void report_drops(system::Periodic& limiter, uint32_t& reported,
                  uint64_t up_ms) {
  const uint32_t dropped = bus::stats().dropped;
  if (dropped == reported || !limiter.take(up_ms)) return;
  ESP_LOGW(kTag, "bus: %u event(s) dropped (%u in total)",
           static_cast<unsigned>(dropped - reported),
           static_cast<unsigned>(dropped));
  reported = dropped;
}

}  // namespace

#ifdef E4M_SELFTEST
namespace e4m::selftest {
void run();
}
#endif

extern "C" void app_main() {
  start_all();
#ifdef E4M_SELFTEST
  selftest::run();
#endif

  // The main task stays: it follows config changes for the LED (the bus
  // handler may not take the settings lock) and reports health. All times
  // here are 64-bit milliseconds of uptime.
  IdleSample idle;
  log_cpu(idle);  // baseline
  system::Periodic health(kFirstHealthMs, kHealthEveryMs);
  system::Periodic drop_warning(0, kDropWarnEveryMs);
  uint32_t drops_reported = 0;
  const uint64_t started_us = static_cast<uint64_t>(esp_timer_get_time());
  const auto uptime_ms = [started_us] {
    return (static_cast<uint64_t>(esp_timer_get_time()) - started_us) / 1000;
  };
  for (;;) {
    const uint32_t wait_ms = health.wait_ms(uptime_ms(), kMaxWaitMs);
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms)) != 0) {
      apply_config_changes();
    }
    if (!g_boot_done_posted) {
      g_boot_done_posted = bus::post(SysEvent::BootDone, bus::kCriticalWaitMs);
    }
    report_drops(drop_warning, drops_reported, uptime_ms());
    if (health.take(uptime_ms())) log_health(idle);
#ifdef E4M_TEST_CRASH_AFTER_BOOT_MS
    // Test image: proves the bootloader rolls back an unconfirmed OTA slot.
    if (ota::pending_verify() && uptime_ms() >= E4M_TEST_CRASH_AFTER_BOOT_MS) {
      ESP_LOGE(kTag, "test crash: aborting while pending verify");
      abort();
    }
#endif
  }
}
