#include <algorithm>
#include <atomic>
#include <cstring>

#include "adapters.hpp"
#include "api_internal.hpp"
#include "e4m/api/platform_state.hpp"
#include "e4m/api/product_state.hpp"
#include "e4m/rtos.hpp"
#include "esp_log.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

namespace e4m::api::detail {
namespace {

const char* const kTag = "api_sse";

constexpr size_t kOpenQueueDepth = 4;
// Results of REST and MQTT commands; a burst must outlast one slow send.
constexpr size_t kResultQueueDepth = 32;
constexpr int kStreamSendTimeoutMs = 300;  // a stalled reader costs this much
constexpr size_t kMaxPublishedLogLines = 4;
constexpr uint64_t kLogPollUs = 500'000;

struct Client {
  SseClientId id = 0;
  httpd_req_t* req = nullptr;  // async copy of the GET /api/events request
  int fd = -1;
  auth::Token token;
};

// Owner of the SseHub and of every SSE socket. The httpd task hands requests
// over through `openq_`, the bus handler command results through `resq_`;
// both wake it with notification bits.
class SseTask final : public ILogVisitor, public ISseWriter {
 public:
  explicit SseTask(const IClock& clock) : clock_(clock), hub_(clock) {}

  bool start();
  bool open(httpd_req_t* req, const auth::Token& token);
  void mark(uint32_t bits) {
    if (task_ != nullptr) xTaskNotify(task_, bits, eSetBits);
  }
  void cmd_result(const HvacCmdResult& r);
  void set_logs(ILogSource* logs) { logs_ = logs; }
  bool closing() const { return closing_.load(); }

  // ILogVisitor
  void on_line(const LogLine& line) override;
  // ISseWriter
  bool write(SseClientId id, std::string_view frame,
             uint32_t timeout_us) override;

 private:
  static void task_entry(void* self) { static_cast<SseTask*>(self)->run(); }
  void run();
  void drain_commands();
  void on_open(const SseOpenReq& o);
  void drop_dead_sessions();
  void finish_streams();
  void publish_dirty(uint32_t bits);
  void refresh_limits();
  void poll_log(uint64_t now);
  void pump();
  void reap();
  Client* find(SseClientId id);
  // `terminal`: end the chunked body politely. Never after a failed send.
  void close_client(SseClientId id, bool terminal);
  size_t open_clients() const;
  TickType_t wait_ticks(uint64_t now) const;

  const IClock& clock_;
  SseHub hub_;
  QueueHandle_t openq_ = nullptr;
  QueueHandle_t resq_ = nullptr;
  std::atomic<uint32_t> result_drops_{0};  // bus handler: count, never log
  std::atomic<bool> closing_{false};       // planned reboot: no new streams
  TaskHandle_t task_ = nullptr;
  ILogSource* logs_ = nullptr;
  Client clients_[kSseMaxClients];
  uint32_t last_log_seq_ = 0;
  uint64_t log_due_ = 0;
  size_t log_published_ = 0;
};

SseTask* g_sse = nullptr;

bool SseTask::start() {
  openq_ = xQueueCreate(kOpenQueueDepth, sizeof(SseOpenReq));
  resq_ = xQueueCreate(kResultQueueDepth, sizeof(HvacCmdResult));
  if (openq_ == nullptr || resq_ == nullptr) return false;
  return xTaskCreate(&SseTask::task_entry, "api_sse", rtos::kStackSse, this,
                     rtos::kPrioSse, &task_) == pdPASS;
}

bool SseTask::open(httpd_req_t* req, const auth::Token& token) {
  if (closing_.load() || uxQueueSpacesAvailable(openq_) == 0) return false;
  httpd_req_t* async = nullptr;
  if (httpd_req_async_handler_begin(req, &async) != ESP_OK) return false;
  const SseOpenReq o{async, token};
  if (xQueueSend(openq_, &o, 0) != pdTRUE) {
    httpd_req_async_handler_complete(async);
    return false;
  }
  mark(kBitQueue);
  return true;
}

// Bus handler (app loop): no logging here, the SSE task reports the drops.
void SseTask::cmd_result(const HvacCmdResult& r) {
  if (xQueueSend(resq_, &r, 0) != pdTRUE) {
    result_drops_.fetch_add(1);
    return;
  }
  mark(kBitQueue);
}

Client* SseTask::find(SseClientId id) {
  for (Client& c : clients_) {
    if (c.id != 0 && c.id == id) return &c;
  }
  return nullptr;
}

size_t SseTask::open_clients() const {
  size_t n = 0;
  for (const Client& c : clients_) n += c.id != 0 ? 1u : 0u;
  return n;
}

void SseTask::close_client(SseClientId id, bool terminal) {
  hub_.close(id);
  Client* c = find(id);
  if (c == nullptr) return;
  httpd_req_t* req = c->req;
  const int fd = c->fd;
  *c = Client{};
  // End the chunked body (best effort), give the request back, then make
  // sure the socket goes away: the browser reconnects by itself.
  if (terminal) httpd_resp_send_chunk(req, nullptr, 0);
  httpd_req_async_handler_complete(req);
  stream_fd_remove(fd);
  httpd_sess_trigger_close(shared.server, fd);
}

bool SseTask::write(SseClientId id, std::string_view frame,
                    uint32_t timeout_us) {
  Client* c = find(id);
  if (c == nullptr) return false;
  const timeval tv = {static_cast<time_t>(timeout_us / 1000000),
                      static_cast<suseconds_t>(timeout_us % 1000000)};
  setsockopt(c->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  return httpd_resp_send_chunk(c->req, frame.data(), frame.size()) == ESP_OK;
}

// Planned restart: the queued `ota`/`cmd` frames and a final `reboot` frame
// go out first (bounded by kSseFinishBudgetUs), then every stream closes.
void SseTask::finish_streams() {
  reap();
  sse_finish_streams(hub_, *this, clock_);
  for (const Client& c : clients_) {
    if (c.id != 0) close_client(c.id, hub_.is_open(c.id));
  }
}

void SseTask::on_open(const SseOpenReq& o) {
  const StateSnapshot snap = read_state();
  const SseOpen op = open_stream(hub_, snap);
  if (op.evicted != 0) close_client(op.evicted, true);
  Client* slot = nullptr;
  for (Client& c : clients_) {
    if (c.id == 0) {
      slot = &c;
      break;
    }
  }
  if (op.id == 0 || slot == nullptr || closing_.load()) {
    if (op.id != 0) hub_.close(op.id);
    httpd_resp_set_status(o.req, "503 Service Unavailable");
    httpd_resp_send(o.req, nullptr, 0);
    httpd_req_async_handler_complete(o.req);
    return;
  }
  slot->id = op.id;
  slot->req = o.req;
  slot->fd = httpd_req_to_sockfd(o.req);
  slot->token = o.token;
  // Before the first byte: outside the httpd request budget, but a reader that
  // stalls costs this task only kStreamSendTimeoutMs per write.
  stream_fd_add(slot->fd);
  const timeval tv = {0, kStreamSendTimeoutMs * 1000};
  setsockopt(slot->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

  httpd_resp_set_type(o.req, "text/event-stream");
  httpd_resp_set_hdr(o.req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(o.req, "X-Accel-Buffering", "no");
  if (httpd_resp_send_chunk(o.req, kSseRetryPreamble.data(),
                            kSseRetryPreamble.size()) != ESP_OK) {
    close_client(op.id, false);
    return;
  }
  if (logs_ != nullptr && open_clients() == 1) {
    last_log_seq_ = logs_->newest_seq();  // history is GET /api/log
  }
}

void SseTask::drain_commands() {
  SseOpenReq o;
  while (xQueueReceive(openq_, &o, 0) == pdTRUE) on_open(o);
  HvacCmdResult r;
  while (xQueueReceive(resq_, &r, 0) == pdTRUE) {
    if (hub_.client_count() > 0) {
      publish_cmd(hub_, r.cmd_id, r.result, r.reason);
    }
  }
  const uint32_t lost = result_drops_.exchange(0);
  if (lost != 0) {
    ESP_LOGW(kTag, "%u command results not queued for the streams",
             static_cast<unsigned>(lost));
  }
}

void SseTask::refresh_limits() {
  lock_settings();
  const Limits l = settings::limits_from(shared.settings->unit());
  const bool display_f = shared.settings->unit().display_f;
  const units::TzRule tz{shared.settings->net().tz_offset_min,
                         static_cast<units::Dst>(shared.settings->net().tz_dst)};
  const bool clock_12h = shared.settings->net().clock_12h;
  unlock_settings();
  shared.snapshot->set_limits(l);  // keeps the unit's `extended` latch
  shared.snapshot->set_display_f(display_f);
  shared.snapshot->set_tz(tz);
  shared.snapshot->set_clock_12h(clock_12h);
}

void SseTask::publish_dirty(uint32_t bits) {
  if ((bits & kBitLimits) != 0) {
    refresh_limits();
    bits |= kBitState;
  }
  if (hub_.client_count() == 0) return;
  const StateSnapshot s = read_state();
  if ((bits & kBitState) != 0) publish_state(hub_, s);
  if ((bits & kBitHvac) != 0) publish_hvac(hub_, s.hvac);
  if ((bits & kBitEnv) != 0) publish_env(hub_, s.env);
  if ((bits & kBitNet) != 0) publish_net(hub_, s.net);
  if ((bits & kBitOta) != 0) {
    publish_ota(hub_, s.sys.ota, shared.snapshot->ota_percent());
  }
}

// alive() does not touch the idle timer: an open tab alone never keeps a
// session going. Checked on every turn, so a logout or a password change
// ends the stream within one wake-up.
void SseTask::drop_dead_sessions() {
  const uint64_t now = clock_.now_us();
  SseClientId dead[kSseMaxClients];
  size_t n = 0;
  lock_api();
  for (const Client& c : clients_) {
    if (c.id != 0 && !shared.sessions->alive(c.token.view(), now)) {
      dead[n++] = c.id;
    }
  }
  unlock_api();
  for (size_t i = 0; i < n; ++i) close_client(dead[i], true);
}

void SseTask::on_line(const LogLine& line) {
  if (log_published_ >= kMaxPublishedLogLines) return;
  if (publish_log(hub_, line)) {
    last_log_seq_ = line.seq;
    ++log_published_;
  }
}

void SseTask::poll_log(uint64_t now) {
  if (logs_ == nullptr || hub_.client_count() == 0 || now < log_due_) return;
  log_due_ = now + kLogPollUs;
  log_published_ = 0;
  logs_->snapshot(last_log_seq_, *this);
}

void SseTask::pump() {
  for (Client& c : clients_) {
    if (c.id == 0) continue;
    const SseClientId id = c.id;
    if (!hub_.is_open(id)) {
      close_client(id, true);
      continue;
    }
    for (size_t sent = 0; sent < kSseQueueMessages; ++sent) {
      const std::string_view frame = hub_.front(id);
      if (frame.empty()) break;
      if (httpd_resp_send_chunk(c.req, frame.data(), frame.size()) != ESP_OK) {
        close_client(id, false);  // the socket is gone or stalled
        break;
      }
      hub_.pop(id);
    }
  }
}

void SseTask::reap() {
  SseClientId ids[8];
  for (;;) {
    const size_t n = hub_.take_dropped(ids, 8);
    if (n == 0) return;
    for (size_t i = 0; i < n; ++i) {
      ESP_LOGW(kTag, "stream %u dropped (slow or evicted)",
               static_cast<unsigned>(ids[i]));
      close_client(ids[i], true);
    }
  }
}

TickType_t SseTask::wait_ticks(uint64_t now) const {
  uint64_t due = UINT64_MAX;
  if (hub_.client_count() > 0) {
    due = hub_.next_due_us();
    if (logs_ != nullptr) due = std::min(due, log_due_);
  }
  if (due == UINT64_MAX) return portMAX_DELAY;
  if (due <= now) return 1;
  const uint64_t ms = std::min<uint64_t>((due - now + 999) / 1000, 60000);
  return pdMS_TO_TICKS(ms) > 0 ? pdMS_TO_TICKS(ms) : 1;
}

void SseTask::run() {
  bool stack_warned = false;
  for (;;) {
    uint32_t bits = 0;
    xTaskNotifyWait(0, UINT32_MAX, &bits, wait_ticks(clock_.now_us()));
    const bool closing = (bits & kBitClose) != 0;
    if (closing) closing_.store(true);
    if ((bits & kBitReopen) != 0) {
      closing_.store(false);
      // The REST reply was 202 long ago: the log stream is how it gets seen.
      ESP_LOGE(kTag, "factory reset failed: settings were not erased");
    }
    if ((bits & kBitUnlock) != 0) {
      lock_api();
      shared.api->clear_lockouts();
      unlock_api();
    }
    drain_commands();
    publish_dirty(bits);
    if (closing) {
      finish_streams();
    } else {
      if (hub_.client_count() > 0) {
        hub_.tick();
        drop_dead_sessions();
        poll_log(clock_.now_us());
      }
      reap();
      pump();
    }
    if (!stack_warned && uxTaskGetStackHighWaterMark(nullptr) < 768) {
      stack_warned = true;
      ESP_LOGW(kTag, "sse stack low: %u bytes never used",
               static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    }
  }
}

}  // namespace

bool sse_start(const IClock& clock) {
  static SseTask task(clock);
  if (g_sse != nullptr) return true;
  if (!task.start()) return false;
  g_sse = &task;
  return true;
}

bool sse_open(httpd_req_t* req, const auth::Token& token) {
  return g_sse != nullptr && g_sse->open(req, token);
}

void sse_mark(uint32_t bits) {
  if (g_sse != nullptr) g_sse->mark(bits);
}

void sse_cmd_result(const HvacCmdResult& r) {
  if (g_sse != nullptr) g_sse->cmd_result(r);
}

void sse_set_log_source(ILogSource* logs) {
  if (g_sse != nullptr) g_sse->set_logs(logs);
}

}  // namespace e4m::api::detail
