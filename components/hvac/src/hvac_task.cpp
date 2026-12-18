#include <atomic>
#include <cstring>
#include <type_traits>

#include "e4m/board.hpp"
#include "e4m/bus.hpp"
#include "e4m/product_events.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/hvac/start.hpp"
#include "e4m/hvac/wait.hpp"
#include "e4m/product_rtos.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "uart_port.hpp"

namespace e4m::hvac {

namespace {

constexpr const char* kTag = "hvac";

constexpr size_t kCmdDepth = 12;  // above the core's own queue depth (8)
constexpr size_t kUartEventDepth = 16;
constexpr uint32_t kMaxSleepMs = 60000;
// State events may wait this long for room on a congested bus.
constexpr uint32_t kPostWaitMs = 10;
// Consecutive zero-wait loops before one tick of sleep is forced.
constexpr uint32_t kMaxSpins = 256;
constexpr uint64_t kFaultLogGapUs = 10ull * 1000 * 1000;

uint64_t now_us() { return static_cast<uint64_t>(esp_timer_get_time()); }

// Command mailbox entry; trivially copyable so the queue can memcpy it.
enum class Op : uint8_t { Wake, Set, Remote };
struct Msg {
  Op op = Op::Wake;
  HvacSetCmd set{};
  RemoteTempCmd remote{};
};
static_assert(std::is_trivially_copyable_v<Msg>);

struct Faults {
  uint32_t fifo_overflow = 0;
  uint32_t buffer_full = 0;
  uint32_t parity = 0;
  uint32_t frame = 0;
  uint32_t bus_drops = 0;
  std::atomic<uint32_t> cmd_drops{0};  // counted on the app event task
  std::atomic<bool> extended{false};   // unit reports the 0.5 C encoding
  uint64_t logged_at_us = 0;
  std::atomic<bool> dirty{false};
};

class BusSink final : public IHvacSink {
 public:
  explicit BusSink(Faults& faults) : faults_(faults) {}

  void link(bool connected) override {
    ESP_LOGI(kTag, "link %s", connected ? "up" : "down");
    post(HvacEvent::Link, HvacLink{connected}, bus::kCriticalWaitMs);
  }
  void settings(const HvacSettings& s) override {
    post(HvacEvent::Settings, HvacSettingsEvt{s}, kPostWaitMs);
  }
  void status(const HvacStatus& s) override {
    post(HvacEvent::Status, HvacStatusEvt{s}, kPostWaitMs);
  }
  void cmd_result(const HvacCmdResult& r) override {
    post(HvacEvent::CmdResult, r, kPostWaitMs);
  }
  void extended_temp(bool on) override { faults_.extended.store(on); }
  // Debug traffic: never worth waiting for.
  void packet(const HvacPacket& p) override { post(HvacEvent::Packet, p, 0); }

 private:
  template <class P>
  void post(HvacEvent id, const P& payload, uint32_t wait_ms) {
    if (bus::post(id, payload, wait_ms)) return;
    ++faults_.bus_drops;
    faults_.dirty.store(true);
  }

  Faults& faults_;
};

struct Runtime {
  Faults faults;
  UartPort uart;
  BusSink sink{faults};
  Hvac hvac{uart, sink};
  Deps deps;
  QueueHandle_t cmd_q = nullptr;
  QueueHandle_t uart_q = nullptr;
  QueueSetHandle_t set = nullptr;
  TaskHandle_t task = nullptr;
  bool started = false;
  std::atomic<bool> running{false};
  std::atomic<bool> config_dirty{false};
  std::atomic<bool> republish{false};
  std::atomic<bool> debug{false};
};

Runtime g;

// ---- bus side: enqueue and return, never touch the core ------------------

bool enqueue(const Msg& m) {
  return xQueueSend(g.cmd_q, &m, 0) == pdTRUE;
}

void wake() {
  Msg m;
  enqueue(m);  // a full mailbox means the actor is busy and will look anyway
}

void on_cmd(void*, int32_t id, const void* data, size_t size) {
  if (!g.running.load() || !data) return;
  Msg m;
  switch (static_cast<CmdEvent>(id)) {
    case CmdEvent::HvacSet:
      if (size != sizeof m.set) return;
      m.op = Op::Set;
      std::memcpy(&m.set, data, sizeof m.set);
      if (!enqueue(m)) {
        // Exactly one result per cmd_id, even when the mailbox is full.
        bus::post(HvacEvent::CmdResult,
                  HvacCmdResult{m.set.cmd_id, CmdResult::Failed,
                                CmdReason::Busy});
      }
      break;
    case CmdEvent::RemoteTemp:
      if (size != sizeof m.remote) return;
      m.op = Op::Remote;
      std::memcpy(&m.remote, data, sizeof m.remote);
      if (!enqueue(m)) {
        g.faults.cmd_drops.fetch_add(1);
        g.faults.dirty.store(true);
      }
      break;
    case CmdEvent::OutdoorTemp:  // for the sensors owner
      break;
  }
}

void on_sys(void*, int32_t id, const void* data, size_t size) {
  if (!g.running.load()) return;
  if (static_cast<SysEvent>(id) == SysEvent::BootDone) {
    // Late subscribers missed our one-shot link and settings events.
    g.republish.store(true);
    wake();
    return;
  }
  if (static_cast<SysEvent>(id) != SysEvent::ConfigChanged) return;
  ConfigChanged c;
  if (!data || size != sizeof c) return;
  std::memcpy(&c, data, sizeof c);
  if (c.group != kUnitGroup) return;
  g.config_dirty.store(true);
  wake();
}

// ---- actor ----------------------------------------------------------------

void load_config() {
  if (!g.deps.config) return;
  Config c;
  if (!g.deps.config(g.deps.ctx, &c)) {
    ESP_LOGW(kTag, "unit settings unavailable, keeping the current limits");
    return;
  }
  g.hvac.set_limits(c.limits);
  g.hvac.set_remote_timeout_s(c.remote_timeout_s);
  ESP_LOGI(kTag, "limits %u..%u C, remote timeout %u s",
           static_cast<unsigned>(c.limits.min_c),
           static_cast<unsigned>(c.limits.max_c),
           static_cast<unsigned>(c.remote_timeout_s));
}

void sync_flags() {
  if (g.config_dirty.exchange(false)) load_config();
  if (g.republish.exchange(false)) g.hvac.republish();
  g.hvac.set_debug_packets(g.debug.load());
}

void report_faults(uint64_t now) {
  Faults& f = g.faults;
  if (!f.dirty.load() || now - f.logged_at_us < kFaultLogGapUs) return;
  f.dirty.store(false);
  f.logged_at_us = now;
  ESP_LOGW(kTag,
           "faults: uart fifo_ovf=%u buf_full=%u parity=%u frame=%u, "
           "dropped bus=%u cmd=%u",
           static_cast<unsigned>(f.fifo_overflow),
           static_cast<unsigned>(f.buffer_full),
           static_cast<unsigned>(f.parity), static_cast<unsigned>(f.frame),
           static_cast<unsigned>(f.bus_drops),
           static_cast<unsigned>(f.cmd_drops.load()));
}

void handle_cmd() {
  Msg m;
  if (xQueueReceive(g.cmd_q, &m, 0) != pdTRUE) return;
  switch (m.op) {
    case Op::Set:
      g.hvac.submit(m.set);
      break;
    case Op::Remote:
      g.hvac.submit(m.remote);
      break;
    case Op::Wake:
      break;
  }
}

void handle_uart_event() {
  uart_event_t ev;
  if (xQueueReceive(g.uart_q, &ev, 0) != pdTRUE) return;
  Faults& f = g.faults;
  switch (ev.type) {
    case UART_FIFO_OVF:
      ++f.fifo_overflow;
      f.dirty.store(true);
      g.uart.flush_rx();
      break;
    case UART_BUFFER_FULL:
      ++f.buffer_full;
      f.dirty.store(true);
      g.uart.flush_rx();
      break;
    case UART_PARITY_ERR:
      ++f.parity;
      f.dirty.store(true);
      break;
    case UART_FRAME_ERR:
      ++f.frame;
      f.dirty.store(true);
      break;
    default:
      break;  // data and break events: tick() drains whatever is there
  }
}

void actor(void*) {
  load_config();
  sync_flags();
  g.hvac.start(now_us());
  ESP_LOGI(kTag, "task running, stack high-water %u B free",
           static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));

  uint32_t spins = 0;
  uint32_t logged_attempts = 0;
  bool logged_stack = false;
  for (;;) {
    sync_flags();
    const uint64_t now = now_us();
    g.hvac.tick(now);
    report_faults(now);
    // Attempts are spaced by the backoff table, so this never floods.
    const uint32_t attempts = g.hvac.counters().connect_attempts;
    if (attempts != logged_attempts) {
      logged_attempts = attempts;
      ESP_LOGI(kTag, "connect attempt %u at %u baud",
               static_cast<unsigned>(attempts),
               static_cast<unsigned>(g.hvac.snapshot().baud));
    }
    if (!logged_stack && g.hvac.connected()) {
      logged_stack = true;
      ESP_LOGI(kTag, "stack high-water %u B free",
               static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    }

    uint32_t ms = ms_until(g.hvac.next_due_us(), now_us(), kMaxSleepMs);
    if (ms == 0) {
      if (++spins > kMaxSpins) {
        ms = 1;
        spins = 0;
      }
    } else {
      spins = 0;
    }
    const QueueSetMemberHandle_t member =
        xQueueSelectFromSet(g.set, pdMS_TO_TICKS(ms));
    if (member == g.cmd_q) {
      handle_cmd();
    } else if (member == g.uart_q) {
      handle_uart_event();
    }
  }
}

bool create_plumbing() {
  g.cmd_q = xQueueCreate(kCmdDepth, sizeof(Msg));
  if (!g.cmd_q) return false;
  if (!g.uart.open(&g.uart_q) || !g.uart_q) return false;
  g.set = xQueueCreateSet(kCmdDepth + kUartEventDepth);
  if (!g.set) return false;
  if (xQueueAddToSet(g.cmd_q, g.set) != pdPASS) return false;
  // A line glitch right after install may already have queued an event, and
  // only an empty queue can join a set.
  uart_event_t ev;
  for (int i = 0; i < 8; ++i) {
    while (xQueueReceive(g.uart_q, &ev, 0) == pdTRUE) {
    }
    if (xQueueAddToSet(g.uart_q, g.set) == pdPASS) return true;
  }
  return false;
}

}  // namespace

bool start(const Deps& deps) {
  if (g.started) return true;
  if (!bus::init()) {
    ESP_LOGE(kTag, "event bus init failed");
    return false;
  }
  g.deps = deps;
  if (!create_plumbing()) {
    ESP_LOGE(kTag, "queue or uart setup failed");
    return false;
  }
  if (!bus::subscribe(bus::base_of<CmdEvent>(), on_cmd, nullptr) ||
      !bus::subscribe(bus::Base::Sys, on_sys, nullptr)) {
    ESP_LOGE(kTag, "bus subscribe failed");
    return false;
  }
  g.running.store(true);
  if (xTaskCreatePinnedToCore(actor, "hvac", rtos::kStackHvac, nullptr,
                              rtos::kPrioHvac, &g.task,
                              rtos::kCoreHvac) != pdPASS) {
    g.running.store(false);
    ESP_LOGE(kTag, "task creation failed");
    return false;
  }
  g.started = true;
  return true;
}

bool extended_temp() { return g.faults.extended.load(); }

void set_debug_packets(bool on) {
  g.debug.store(on);
  if (g.running.load()) wake();
}

}  // namespace e4m::hvac
