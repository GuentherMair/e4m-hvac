#include <atomic>
#include <cstdint>
#include <cstring>

#include "e4m/bus.hpp"
#include "e4m/bus_capacity.hpp"
#include "e4m/bus_inflight.hpp"
#include "e4m/bus_latest.hpp"
#include "e4m/bus_stats.hpp"
#include "e4m/rtos.hpp"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

// IDF implementation of e4m/bus.hpp: one dedicated esp_event loop with its
// own task, one esp_event base per bus::Base. esp_event hands handlers no
// payload size, so every payload travels behind a one byte length prefix.
// Latest-value ids (bus_latest.hpp) keep their payload in a slot instead.
namespace e4m::bus {
namespace {

const char* const kTag = "bus";

constexpr size_t kBaseCount = 7;
constexpr size_t kMaxSubscribers = kSubscriberCapacity;
constexpr uint32_t kSlowHandlerUs = 1000;
constexpr int64_t kSlowLogGapUs = 1'000'000;

#ifdef NDEBUG
constexpr bool kProfile = false;
#else
constexpr bool kProfile = true;
#endif

ESP_EVENT_DEFINE_BASE(E4M_SYS_EVENT);
ESP_EVENT_DEFINE_BASE(E4M_NET_EVENT);
ESP_EVENT_DEFINE_BASE(E4M_HVAC_EVENT);
ESP_EVENT_DEFINE_BASE(E4M_CMD_EVENT);
ESP_EVENT_DEFINE_BASE(E4M_SENSOR_EVENT);
ESP_EVENT_DEFINE_BASE(E4M_MQTT_EVENT);
ESP_EVENT_DEFINE_BASE(E4M_UI_EVENT);

// Indexed by bus::Base.
const esp_event_base_t kBases[kBaseCount] = {
    E4M_SYS_EVENT,    E4M_NET_EVENT,  E4M_HVAC_EVENT, E4M_CMD_EVENT,
    E4M_SENSOR_EVENT, E4M_MQTT_EVENT, E4M_UI_EVENT,
};

struct Subscription {
  Handler handler = nullptr;
  void* ctx = nullptr;
};

struct SpinLock {
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  void enter() { portENTER_CRITICAL(&mux); }
  void exit() { portEXIT_CRITICAL(&mux); }
};

enum State : int { kUninit, kBusy, kReady };

std::atomic<int> g_state{kUninit};
esp_event_loop_handle_t g_loop = nullptr;
StaticSemaphore_t g_mutex_storage;
SemaphoreHandle_t g_mutex = nullptr;  // guards g_subs/g_sub_count writes
Subscription g_subs[kMaxSubscribers];
std::atomic<uint32_t> g_sub_count{0};  // written under g_mutex

Inflight g_inflight;
SpinLock g_latest_lock;
LatestStore<SpinLock> g_latest(g_latest_lock);
// Off when the dequeue hook could not be registered: without it a pending
// flag might never clear, so every event then travels with its payload.
std::atomic<bool> g_latest_on{false};
std::atomic<uint32_t> g_posted{0};
std::atomic<uint32_t> g_dropped{0};
std::atomic<uint32_t> g_slowest_us{0};
int64_t g_slow_logged_us = -kSlowLogGapUs;       // loop task only

// The post path never logs (it may run on any task, with locks held):
// drops are counted and reported from the health log.
bool count_drop() {
  g_dropped.fetch_add(1, std::memory_order_relaxed);
  return false;
}

void note_latency(const Subscription& sub, esp_event_base_t base, int32_t id,
                  int64_t started_us) {
  const int64_t dt = esp_timer_get_time() - started_us;
  const uint32_t us = dt < 0 ? 0 : (dt > UINT32_MAX ? UINT32_MAX : dt);
  uint32_t seen = g_slowest_us.load(std::memory_order_relaxed);
  while (us > seen && !g_slowest_us.compare_exchange_weak(
                          seen, us, std::memory_order_relaxed)) {
  }
  const int64_t now = esp_timer_get_time();
  if (us > kSlowHandlerUs && now - g_slow_logged_us >= kSlowLogGapUs) {
    g_slow_logged_us = now;
    ESP_LOGW(kTag, "slow handler %p on %s/%d: %u us (limit %u)",
             reinterpret_cast<const void*>(sub.handler), base,
             static_cast<int>(id), static_cast<unsigned>(us),
             static_cast<unsigned>(kSlowHandlerUs));
  }
}

// Index of one of our esp_event bases (= bus::Base), kBaseCount if foreign.
size_t base_index(esp_event_base_t base) {
  size_t b = 0;
  while (b < kBaseCount && kBases[b] != base) ++b;
  return b;
}

// Heap bytes esp_event holds for a payload: our length byte plus the data.
uint32_t payload_bytes(size_t size) {
  return size != 0 ? static_cast<uint32_t>(size + 1) : 0;
}

// Loop-level handler: it sits in the first loop node, so it runs before
// every subscriber, once per event. Takes the event out of the in-flight
// count; esp_event's own cleanup events carry a base that is not ours.
void on_dequeue(void*, esp_event_base_t base, int32_t id, void* data) {
  const size_t b = base_index(base);
  if (b == kBaseCount) return;
  const uint32_t bytes =
      data != nullptr
          ? payload_bytes(static_cast<const uint8_t*>(data)[0])
          : 0;
  g_inflight.leave(bytes);
  // A notification nobody takes (no subscriber on its base yet) must not
  // leave its flag set.
  g_latest.clear_pending(static_cast<Base>(b), id);
}

void dispatch(void* arg, esp_event_base_t base, int32_t id, void* data) {
  const auto* sub = static_cast<const Subscription*>(arg);
  // Copy out: handlers get aligned bytes and cannot see the loop's buffer.
  // A latest-value notification has no data: the value comes from its slot.
  alignas(8) uint8_t payload[kMaxEventPayload];
  size_t size = 0;
  if (data == nullptr) {
    g_latest.take(static_cast<Base>(base_index(base)), id, payload, size);
  } else {
    const auto* env = static_cast<const uint8_t*>(data);
    size = env[0] > kMaxEventPayload ? kMaxEventPayload : env[0];
    std::memcpy(payload, env + 1, size);
  }
  const int64_t started = kProfile ? esp_timer_get_time() : 0;
  sub->handler(sub->ctx, id, size != 0 ? payload : nullptr, size);
  if (kProfile) note_latency(*sub, base, id, started);
}

}  // namespace

bool init() {
  if (g_state.load(std::memory_order_acquire) == kReady) return true;

  int expected = kUninit;
  if (!g_state.compare_exchange_strong(expected, kBusy)) {
    while (g_state.load(std::memory_order_acquire) == kBusy) vTaskDelay(1);
    return g_state.load(std::memory_order_acquire) == kReady;
  }

  esp_event_loop_args_t args = {};
  args.queue_size = rtos::kQueueAppEvents;
  args.task_name = "app_evt";
  args.task_priority = rtos::kPrioAppEvents;
  args.task_stack_size = rtos::kStackAppEvents;
  args.task_core_id = tskNO_AFFINITY;
  const esp_err_t err = esp_event_loop_create(&args, &g_loop);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "esp_event_loop_create failed: %s", esp_err_to_name(err));
    g_state.store(kUninit, std::memory_order_release);
    return false;
  }
  // Must be the first registration: loop-level handlers of the first loop
  // node run before the base-level subscribers.
  const esp_err_t reg = esp_event_handler_instance_register_with(
      g_loop, ESP_EVENT_ANY_BASE, ESP_EVENT_ANY_ID, &on_dequeue, nullptr,
      nullptr);
  if (reg == ESP_OK) {
    g_latest_on.store(true, std::memory_order_release);
  } else {
    ESP_LOGW(kTag, "counters and coalescing off: %s", esp_err_to_name(reg));
  }
  g_mutex = xSemaphoreCreateMutexStatic(&g_mutex_storage);
  g_state.store(kReady, std::memory_order_release);
  ESP_LOGI(kTag, "event loop ready: queue %d, %u subscriber slots",
           static_cast<int>(rtos::kQueueAppEvents),
           static_cast<unsigned>(kMaxSubscribers));
  return true;
}

bool post_raw(Base base, int32_t id, const void* data, size_t size,
              uint32_t timeout_ms) {
  const size_t b = static_cast<size_t>(base);
  if (b >= kBaseCount || size > kMaxEventPayload ||
      (size != 0 && data == nullptr)) {
    return count_drop();
  }
  // esp_event_post_to is task-only.
  if (xPortInIsrContext() || !init()) return count_drop();
  // esp_event posts with 0 ticks from the loop's own task, whatever
  // timeout is passed, so a handler never waits for its own queue.

  // A latest-value id writes its slot; a notification is queued only if
  // none is pending, and then it carries no payload.
  bool notify = false;
  if (g_latest_on.load(std::memory_order_acquire)) {
    using Write = LatestStore<SpinLock>::Write;
    switch (g_latest.write(base, id, data, size)) {
      case Write::BadSize: return count_drop();
      case Write::Absorbed: return true;
      case Write::PostNeeded: notify = true; break;
      case Write::NotLatest: break;
    }
  }
  const size_t sent = notify ? 0 : size;
  uint8_t env[1 + kMaxEventPayload];
  if (sent != 0) {
    env[0] = static_cast<uint8_t>(sent);
    std::memcpy(env + 1, data, sent);
  }
  // Counted first: the event may be dispatched before the post returns.
  g_inflight.enter(payload_bytes(sent));
  const esp_err_t err = esp_event_post_to(
      g_loop, kBases[b], id, sent != 0 ? env : nullptr,
      sent != 0 ? sent + 1 : 0, pdMS_TO_TICKS(timeout_ms));
  if (err != ESP_OK) {
    g_inflight.leave(payload_bytes(sent));
    if (notify) g_latest.clear_pending(base, id);
    return count_drop();
  }
  g_posted.fetch_add(1, std::memory_order_relaxed);
  return true;
}

bool subscribe(Base base, Handler handler, void* ctx) {
  const size_t b = static_cast<size_t>(base);
  if (handler == nullptr || b >= kBaseCount || !init()) return false;

  xSemaphoreTake(g_mutex, portMAX_DELAY);
  bool ok = false;
  const uint32_t used = g_sub_count.load(std::memory_order_relaxed);
  if (used >= kMaxSubscribers) {
    ESP_LOGE(kTag, "subscriber table full (%u)",
             static_cast<unsigned>(kMaxSubscribers));
  } else {
    Subscription& sub = g_subs[used];
    sub.handler = handler;
    sub.ctx = ctx;
    const esp_err_t err = esp_event_handler_instance_register_with(
        g_loop, kBases[b], ESP_EVENT_ANY_ID, &dispatch, &sub, nullptr);
    if (err == ESP_OK) {
      g_sub_count.store(used + 1, std::memory_order_relaxed);
      ok = true;
    } else {
      ESP_LOGE(kTag, "subscribe failed: %s", esp_err_to_name(err));
    }
  }
  xSemaphoreGive(g_mutex);
  return ok;
}

Stats stats() {
  Stats s;
  s.posted = g_posted.load(std::memory_order_relaxed);
  s.dropped = g_dropped.load(std::memory_order_relaxed);
  s.slowest_handler_us = g_slowest_us.load(std::memory_order_relaxed);
  s.subscribers_used = g_sub_count.load(std::memory_order_relaxed);
  s.subscribers_capacity = kMaxSubscribers;
  s.queue_peak = g_inflight.peak_events();
  s.payload_peak_bytes = g_inflight.peak_bytes();
  s.coalesced = g_latest.coalesced();
  return s;
}

}  // namespace e4m::bus
