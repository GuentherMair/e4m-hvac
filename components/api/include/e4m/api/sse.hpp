#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/ports.hpp"

// ENGINE: bounded server-sent-events fan-out. Pure bookkeeping: the glue
// owns the sockets, asks front() for the next frame and calls pop() after it
// was written. Nothing here blocks or allocates.
namespace e4m::api {

constexpr size_t kSseMaxClients = 3;
constexpr size_t kSseQueueMessages = 8;
constexpr size_t kSseQueueBytes = 3072;  // per client, frames included
constexpr size_t kSseMessageMax = 1280;  // one framed event
constexpr uint64_t kSsePingIntervalUs = 15'000'000;
constexpr std::string_view kSseRetryPreamble = "retry: 3000\n\n";
// Planned restart: queued frames plus one `reboot` frame, then close. The
// restart is at least 500 ms away; the whole flush stays inside the budget.
constexpr std::string_view kSseRebootEvent = "reboot";
constexpr uint64_t kSseFinishBudgetUs = 300'000;
constexpr uint32_t kSseFinishWriteUs = 100'000;  // one stalled write, at most

using SseClientId = uint32_t;  // 0 is never a valid id

// `event: <name>\ndata: <data>\n\n` into out; returns the length or 0 when
// the name is not [a-z_]{1,16}, data holds CR/LF, or it does not fit.
size_t sse_frame(char* out, size_t cap, std::string_view event,
                 std::string_view data);

struct SseOpen {
  SseClientId id = 0;
  SseClientId evicted = 0;  // the oldest client that made room, 0 = none
};

class SseHub {
 public:
  explicit SseHub(const IClock& clock);

  // The fourth client evicts the oldest one.
  SseOpen open();
  void close(SseClientId id);  // idempotent
  // Authority for the glue: false once closed, evicted or dropped as slow.
  bool is_open(SseClientId id) const;
  size_t client_count() const;
  size_t open_ids(SseClientId* out, size_t cap) const;

  // Queues the frame for every client. A client whose queue is full (8
  // messages or its byte budget) is dropped, never buffered further.
  // False when the event name or data is not frameable.
  bool publish(std::string_view event, std::string_view data);
  // Same for one client (the initial `state`).
  bool send_to(SseClientId id, std::string_view event, std::string_view data);

  // Queues a `ping` for all clients when 15 s passed since the last one.
  void tick();
  uint64_t next_due_us() const { return next_ping_us_; }

  // Next frame for the client (empty when none, or the client is gone).
  std::string_view front(SseClientId id) const;
  void pop(SseClientId id);
  size_t pending(SseClientId id) const;

  // Ids evicted or dropped since the last call (up to cap).
  size_t take_dropped(SseClientId* out, size_t cap);
  uint32_t slow_drops() const { return slow_drops_; }

 private:
  struct Client {
    bool used = false;
    SseClientId id = 0;
    size_t head = 0;  // arena bytes in use: [head, tail)
    size_t tail = 0;
    size_t first = 0;  // index of the oldest length
    size_t count = 0;
    std::array<uint16_t, kSseQueueMessages> lens{};
    std::array<char, kSseQueueBytes> arena{};
  };

  Client* find(SseClientId id);
  const Client* find(SseClientId id) const;
  bool push(Client& c, const char* frame, size_t len);
  void drop(Client& c, bool slow);

  const IClock& clock_;
  std::array<Client, kSseMaxClients> clients_{};
  SseClientId next_id_ = 1;
  uint64_t next_ping_us_;
  std::array<SseClientId, 8> dropped_{};
  size_t dropped_count_ = 0;
  uint32_t slow_drops_ = 0;
};

// Socket seam of sse_finish_streams: one frame to the client's socket.
class ISseWriter {
 public:
  virtual ~ISseWriter() = default;
  // False when the write failed or did not finish within timeout_us.
  virtual bool write(SseClientId id, std::string_view frame,
                     uint32_t timeout_us) = 0;
};

// Delivers every queued frame, then a `reboot` frame, to each client within
// kSseFinishBudgetUs. A client that fails, or is not served in time, is
// closed in the hub; the ones still open got it all and may be ended
// politely by the glue.
void sse_finish_streams(SseHub& hub, ISseWriter& out, const IClock& clock);

}  // namespace e4m::api
