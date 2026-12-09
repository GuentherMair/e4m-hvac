#include "adapters.hpp"

#include <cinttypes>
#include <ctime>

#include "e4m/bus.hpp"
#include "e4m/events.hpp"
#include "e4m/system/start.hpp"
#include "e4m/units/local_time.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"

namespace e4m::api::detail {
namespace {

const char* const kTag = "api";

// The net actor keeps this many raw scan entries (net_service.cpp).
static_assert(IWifiScan::kRawMax == 48);

esp_log_level_t esp_level(LogLevel l) {
  switch (l) {
    case LogLevel::Error: return ESP_LOG_ERROR;
    case LogLevel::Warn: return ESP_LOG_WARN;
    case LogLevel::Info: return ESP_LOG_INFO;
    case LogLevel::Debug: return ESP_LOG_DEBUG;
  }
  return ESP_LOG_INFO;
}

constexpr uint32_t kRestIdMax = 0x7FFFFFFFu;

}  // namespace

StateSnapshot read_state() {
  StateSnapshot s = shared.snapshot->get();
  s.sys.uptime_s = static_cast<uint64_t>(esp_timer_get_time()) / 1000000ull;
  s.sys.heap_free = esp_get_free_heap_size();
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  if (units::clock_valid(now)) {
    s.sys.epoch_s = now;
    s.sys.utc_offset_min =
        static_cast<int16_t>(units::utc_offset_min(s.tz, now));
  }
  return s;
}

void EspLog::line(LogLevel level, std::string_view text) {
  const int n = static_cast<int>(text.size());
  switch (level) {
    case LogLevel::Error: ESP_LOGE(kTag, "%.*s", n, text.data()); break;
    case LogLevel::Warn: ESP_LOGW(kTag, "%.*s", n, text.data()); break;
    case LogLevel::Info: ESP_LOGI(kTag, "%.*s", n, text.data()); break;
    case LogLevel::Debug: ESP_LOGD(kTag, "%.*s", n, text.data()); break;
  }
}

// ---- debug -----------------------------------------------------------------

DebugState DebugControl::state() const {
  std::lock_guard<std::mutex> g(mu_);
  return state_;
}

void DebugControl::merge(const DebugPatch& p) {
  std::lock_guard<std::mutex> g(mu_);
  if (p.mqtt_log) state_.mqtt_log = *p.mqtt_log;
  if (p.packets) state_.packets = *p.packets;
  if (p.log_level) state_.log_level = *p.log_level;
}

void DebugControl::mirror(const DebugPatch& p) { merge(p); }

void DebugControl::apply(const DebugPatch& p) {
  merge(p);
  if (p.log_level) esp_log_level_set("*", esp_level(*p.log_level));
  if (hook_.apply != nullptr) hook_.apply(hook_.ctx, p);
}

// ---- system ----------------------------------------------------------------

void SystemControl::request_reboot(RebootReason reason, uint64_t delay_us) {
  system::request_reboot(reason, delay_us);
}

void SystemControl::request_factory_reset() { system::request_factory_reset(); }

// ---- commands --------------------------------------------------------------

uint32_t CommandSink::next_cmd_id() {
  uint32_t id = next_.fetch_add(1);
  if (id == 0 || id > kRestIdMax) {  // wrap inside the REST range
    next_.store(2);
    id = 1;
  }
  return id;
}

Post CommandSink::post(const HvacSetCmd& cmd) {
  return bus::post(CmdEvent::HvacSet, cmd, 0) ? Post::Ok : Post::Busy;
}

Post CommandSink::post(const RemoteTempCmd& cmd) {
  return bus::post(CmdEvent::RemoteTemp, cmd, 0) ? Post::Ok : Post::Busy;
}

}  // namespace e4m::api::detail
