#include "e4m/api/sse.hpp"

#include <cstring>

namespace e4m::api {
namespace {

bool valid_event_name(std::string_view n) {
  if (n.empty() || n.size() > 16) return false;
  for (char c : n) {
    if (!((c >= 'a' && c <= 'z') || c == '_')) return false;
  }
  return true;
}

bool has_line_break(std::string_view s) {
  for (char c : s) {
    if (c == '\n' || c == '\r') return true;
  }
  return false;
}

}  // namespace

size_t sse_frame(char* out, size_t cap, std::string_view event,
                 std::string_view data) {
  if (out == nullptr || !valid_event_name(event) || has_line_break(data)) {
    return 0;
  }
  constexpr std::string_view kEvent = "event: ";
  constexpr std::string_view kData = "\ndata: ";
  const size_t total =
      kEvent.size() + event.size() + kData.size() + data.size() + 2;
  if (total + 1 > cap) return 0;
  char* p = out;
  std::memcpy(p, kEvent.data(), kEvent.size());
  p += kEvent.size();
  std::memcpy(p, event.data(), event.size());
  p += event.size();
  std::memcpy(p, kData.data(), kData.size());
  p += kData.size();
  if (!data.empty()) std::memcpy(p, data.data(), data.size());
  p += data.size();
  *p++ = '\n';
  *p++ = '\n';
  *p = '\0';
  return total;
}

SseHub::SseHub(const IClock& clock)
    : clock_(clock), next_ping_us_(clock.now_us() + kSsePingIntervalUs) {}

SseHub::Client* SseHub::find(SseClientId id) {
  if (id == 0) return nullptr;
  for (Client& c : clients_) {
    if (c.used && c.id == id) return &c;
  }
  return nullptr;
}

const SseHub::Client* SseHub::find(SseClientId id) const {
  return const_cast<SseHub*>(this)->find(id);
}

void SseHub::drop(Client& c, bool slow) {
  if (dropped_count_ == dropped_.size()) {  // forget the oldest note
    for (size_t i = 1; i < dropped_.size(); ++i) dropped_[i - 1] = dropped_[i];
    --dropped_count_;
  }
  dropped_[dropped_count_++] = c.id;
  if (slow) ++slow_drops_;
  c.used = false;
  c.id = 0;
  c.head = c.tail = c.first = c.count = 0;
}

SseOpen SseHub::open() {
  SseOpen result;
  Client* slot = nullptr;
  for (Client& c : clients_) {
    if (!c.used) {
      slot = &c;
      break;
    }
  }
  if (slot == nullptr) {
    // Ids grow with time, so the smallest one is the oldest client.
    slot = &clients_[0];
    for (Client& c : clients_) {
      if (c.id < slot->id) slot = &c;
    }
    result.evicted = slot->id;
    drop(*slot, false);
  }
  slot->used = true;
  slot->id = next_id_++;
  if (next_id_ == 0) next_id_ = 1;
  slot->head = slot->tail = slot->first = slot->count = 0;
  result.id = slot->id;
  return result;
}

void SseHub::close(SseClientId id) {
  Client* c = find(id);
  if (c == nullptr) return;
  c->used = false;
  c->id = 0;
  c->head = c->tail = c->first = c->count = 0;
}

bool SseHub::is_open(SseClientId id) const { return find(id) != nullptr; }

size_t SseHub::client_count() const {
  size_t n = 0;
  for (const Client& c : clients_) n += c.used ? 1u : 0u;
  return n;
}

size_t SseHub::open_ids(SseClientId* out, size_t cap) const {
  size_t n = 0;
  for (const Client& c : clients_) {
    if (c.used && n < cap) out[n++] = c.id;
  }
  return n;
}

bool SseHub::push(Client& c, const char* frame, size_t len) {
  if (c.count >= kSseQueueMessages) return false;
  if (c.count == 0) c.head = c.tail = 0;
  if (c.tail + len > kSseQueueBytes) {
    if (c.head == 0) return false;
    // Slide the live bytes to the front: the front frame stays contiguous.
    std::memmove(c.arena.data(), c.arena.data() + c.head, c.tail - c.head);
    c.tail -= c.head;
    c.head = 0;
    if (c.tail + len > kSseQueueBytes) return false;
  }
  std::memcpy(c.arena.data() + c.tail, frame, len);
  c.tail += len;
  c.lens[(c.first + c.count) % kSseQueueMessages] = static_cast<uint16_t>(len);
  ++c.count;
  return true;
}

bool SseHub::publish(std::string_view event, std::string_view data) {
  char frame[kSseMessageMax + 1];
  const size_t n = sse_frame(frame, sizeof frame, event, data);
  if (n == 0 || n > kSseMessageMax) return false;
  for (Client& c : clients_) {
    if (c.used && !push(c, frame, n)) drop(c, true);
  }
  return true;
}

bool SseHub::send_to(SseClientId id, std::string_view event,
                     std::string_view data) {
  Client* c = find(id);
  if (c == nullptr) return false;
  char frame[kSseMessageMax + 1];
  const size_t n = sse_frame(frame, sizeof frame, event, data);
  if (n == 0 || n > kSseMessageMax) return false;
  if (!push(*c, frame, n)) drop(*c, true);
  return true;
}

void SseHub::tick() {
  const uint64_t now = clock_.now_us();
  if (now < next_ping_us_) return;
  next_ping_us_ = now + kSsePingIntervalUs;
  publish("ping", "{}");
}

std::string_view SseHub::front(SseClientId id) const {
  const Client* c = find(id);
  if (c == nullptr || c->count == 0) return {};
  return {c->arena.data() + c->head, c->lens[c->first]};
}

void SseHub::pop(SseClientId id) {
  Client* c = find(id);
  if (c == nullptr || c->count == 0) return;
  c->head += c->lens[c->first];
  c->first = (c->first + 1) % kSseQueueMessages;
  --c->count;
  if (c->count == 0) c->head = c->tail = 0;
}

size_t SseHub::pending(SseClientId id) const {
  const Client* c = find(id);
  return c == nullptr ? 0 : c->count;
}

size_t SseHub::take_dropped(SseClientId* out, size_t cap) {
  const size_t n = dropped_count_ < cap ? dropped_count_ : cap;
  for (size_t i = 0; i < n; ++i) out[i] = dropped_[i];
  for (size_t i = n; i < dropped_count_; ++i) dropped_[i - n] = dropped_[i];
  dropped_count_ -= n;
  return n;
}

namespace {

// Writes every queued frame of every client until the deadline.
void flush_queues(SseHub& hub, ISseWriter& out, const IClock& clock,
                  uint64_t deadline) {
  SseClientId ids[kSseMaxClients];
  const size_t n = hub.open_ids(ids, kSseMaxClients);
  for (size_t i = 0; i < n; ++i) {
    for (;;) {
      const std::string_view frame = hub.front(ids[i]);
      if (frame.empty()) break;
      const uint64_t now = clock.now_us();
      if (now >= deadline) return;
      const uint64_t left = deadline - now;
      const uint32_t timeout = left < kSseFinishWriteUs
                                   ? static_cast<uint32_t>(left)
                                   : kSseFinishWriteUs;
      if (!out.write(ids[i], frame, timeout)) {
        hub.close(ids[i]);
        break;
      }
      hub.pop(ids[i]);
    }
  }
}

// Closes what still has frames queued: the deadline passed before them.
void close_unserved(SseHub& hub) {
  SseClientId ids[kSseMaxClients];
  const size_t n = hub.open_ids(ids, kSseMaxClients);
  for (size_t i = 0; i < n; ++i) {
    if (hub.pending(ids[i]) != 0) hub.close(ids[i]);
  }
}

}  // namespace

void sse_finish_streams(SseHub& hub, ISseWriter& out, const IClock& clock) {
  const uint64_t deadline = clock.now_us() + kSseFinishBudgetUs;
  flush_queues(hub, out, clock, deadline);
  close_unserved(hub);  // a full queue cannot take the reboot frame anyway
  hub.publish(kSseRebootEvent, "{}");
  flush_queues(hub, out, clock, deadline);
  close_unserved(hub);
}

}  // namespace e4m::api
