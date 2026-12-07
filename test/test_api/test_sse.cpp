#include <unity.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "api_suites.hpp"
#include "e4m/api/platform_state.hpp"
#include "e4m/api/product_state.hpp"
#include "e4m/api/sse.hpp"
#include "fake_clock.hpp"

using namespace e4m;
using namespace e4m::api;

namespace {

std::string frame_of(std::string_view ev, std::string_view data) {
  return "event: " + std::string(ev) + "\ndata: " + std::string(data) + "\n\n";
}

std::string next(SseHub& hub, SseClientId id) {
  const std::string s(hub.front(id));
  if (!s.empty()) hub.pop(id);
  return s;
}

void test_frame_format() {
  char buf[128];
  const size_t n = sse_frame(buf, sizeof buf, "state", "{\"a\":1}");
  TEST_ASSERT_EQUAL_STRING("event: state\ndata: {\"a\":1}\n\n",
                           std::string(buf, n).c_str());
  TEST_ASSERT_EQUAL_UINT(0, buf[n]);
}

void test_frame_rejects_bad_names_and_data() {
  char buf[256];
  const char* bad_names[] = {"", "State", "a b", "a\nb", "a:b", "x-y",
                             "abcdefghijklmnopq", "1"};
  for (const char* b : bad_names) {
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, sse_frame(buf, sizeof buf, b, "{}"), b);
  }
  TEST_ASSERT_EQUAL_UINT(0, sse_frame(buf, sizeof buf, "ok", "a\nb"));
  TEST_ASSERT_EQUAL_UINT(0, sse_frame(buf, sizeof buf, "ok", "a\rb"));
  TEST_ASSERT_EQUAL_UINT(0, sse_frame(buf, sizeof buf, "ok", "a\r\n\r\nevent: x"));
  TEST_ASSERT_TRUE(sse_frame(buf, sizeof buf, "ok", "\"a\\nb\"") > 0);
  TEST_ASSERT_TRUE(sse_frame(buf, sizeof buf, "snake_case", "{}") > 0);
}

void test_frame_capacity_boundary() {
  const std::string want = frame_of("ev", "{}");
  char buf[64];
  TEST_ASSERT_EQUAL_UINT(want.size(),
                         sse_frame(buf, want.size() + 1, "ev", "{}"));
  TEST_ASSERT_EQUAL_UINT(0, sse_frame(buf, want.size(), "ev", "{}"));
  TEST_ASSERT_EQUAL_UINT(0, sse_frame(buf, 0, "ev", "{}"));
  TEST_ASSERT_EQUAL_UINT(0, sse_frame(nullptr, 0, "ev", "{}"));
}

void test_open_close_and_ids() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  TEST_ASSERT_EQUAL_UINT(0, hub.client_count());
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  TEST_ASSERT_TRUE(a.id != 0 && b.id != 0 && a.id != b.id);
  TEST_ASSERT_EQUAL_UINT(0, a.evicted);
  TEST_ASSERT_EQUAL_UINT(2, hub.client_count());
  TEST_ASSERT_TRUE(hub.is_open(a.id));
  hub.close(a.id);
  hub.close(a.id);  // idempotent
  TEST_ASSERT_FALSE(hub.is_open(a.id));
  TEST_ASSERT_TRUE(hub.is_open(b.id));
  TEST_ASSERT_EQUAL_UINT(1, hub.client_count());
  TEST_ASSERT_FALSE(hub.is_open(0));
  TEST_ASSERT_FALSE(hub.is_open(12345));
  hub.close(0);
  hub.close(12345);
}

void test_fourth_client_evicts_the_oldest() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  const SseOpen c = hub.open();
  TEST_ASSERT_EQUAL_UINT(3, hub.client_count());
  const SseOpen d = hub.open();
  TEST_ASSERT_EQUAL_UINT(a.id, d.evicted);
  TEST_ASSERT_EQUAL_UINT(3, hub.client_count());
  TEST_ASSERT_FALSE(hub.is_open(a.id));
  TEST_ASSERT_TRUE(hub.is_open(b.id));
  TEST_ASSERT_TRUE(hub.is_open(c.id));
  TEST_ASSERT_TRUE(hub.is_open(d.id));
  const SseOpen e = hub.open();
  TEST_ASSERT_EQUAL_UINT(b.id, e.evicted);

  SseClientId dropped[8];
  const size_t n = hub.take_dropped(dropped, 8);
  TEST_ASSERT_EQUAL_UINT(2, n);
  TEST_ASSERT_EQUAL_UINT(a.id, dropped[0]);
  TEST_ASSERT_EQUAL_UINT(b.id, dropped[1]);
  TEST_ASSERT_EQUAL_UINT(0, hub.take_dropped(dropped, 8));
  // An evicted client's queue is gone.
  TEST_ASSERT_TRUE(hub.front(a.id).empty());
}

void test_evicting_after_a_close_picks_the_oldest_remaining() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  const SseOpen c = hub.open();
  hub.close(b.id);
  const SseOpen d = hub.open();  // a free slot: no eviction
  TEST_ASSERT_EQUAL_UINT(0, d.evicted);
  const SseOpen e = hub.open();  // full: oldest is a
  TEST_ASSERT_EQUAL_UINT(a.id, e.evicted);
  TEST_ASSERT_TRUE(hub.is_open(c.id));
}

void test_publish_reaches_all_clients_in_order() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  TEST_ASSERT_TRUE(hub.publish("hvac", "{\"n\":1}"));
  TEST_ASSERT_TRUE(hub.publish("env", "{\"n\":2}"));
  TEST_ASSERT_EQUAL_UINT(2, hub.pending(a.id));
  for (SseClientId id : {a.id, b.id}) {
    TEST_ASSERT_EQUAL_STRING(frame_of("hvac", "{\"n\":1}").c_str(),
                             next(hub, id).c_str());
    TEST_ASSERT_EQUAL_STRING(frame_of("env", "{\"n\":2}").c_str(),
                             next(hub, id).c_str());
    TEST_ASSERT_TRUE(next(hub, id).empty());
  }
}

void test_publish_without_clients_and_invalid_input() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  TEST_ASSERT_TRUE(hub.publish("hvac", "{}"));  // nobody listens: fine
  const SseOpen a = hub.open();
  TEST_ASSERT_FALSE(hub.publish("BAD", "{}"));
  TEST_ASSERT_FALSE(hub.publish("ok", "line1\nline2"));
  TEST_ASSERT_FALSE(hub.publish("ok", std::string(kSseMessageMax, 'x')));
  TEST_ASSERT_EQUAL_UINT(0, hub.pending(a.id));
  // Largest data that still frames.
  const std::string frame_overhead = frame_of("ok", "");
  const std::string big(kSseMessageMax - frame_overhead.size(), 'x');
  TEST_ASSERT_TRUE(hub.publish("ok", big));
  TEST_ASSERT_EQUAL_UINT(kSseMessageMax, hub.front(a.id).size());
  TEST_ASSERT_FALSE(hub.publish("ok", big + "x"));
}

void test_send_to_targets_one_client() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  TEST_ASSERT_TRUE(hub.send_to(a.id, "state", "{}"));
  TEST_ASSERT_EQUAL_UINT(1, hub.pending(a.id));
  TEST_ASSERT_EQUAL_UINT(0, hub.pending(b.id));
  TEST_ASSERT_FALSE(hub.send_to(999, "state", "{}"));
  TEST_ASSERT_FALSE(hub.send_to(a.id, "State", "{}"));
}

void test_ninth_message_drops_a_slow_client() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen slow = hub.open();
  const SseOpen fast = hub.open();
  for (size_t i = 0; i < kSseQueueMessages; ++i) {
    TEST_ASSERT_TRUE(hub.publish("env", "{}"));
    next(hub, fast.id);  // the fast client keeps up
  }
  TEST_ASSERT_TRUE(hub.is_open(slow.id));
  TEST_ASSERT_EQUAL_UINT(kSseQueueMessages, hub.pending(slow.id));
  TEST_ASSERT_TRUE(hub.publish("env", "{}"));  // the ninth
  TEST_ASSERT_FALSE(hub.is_open(slow.id));
  TEST_ASSERT_TRUE(hub.is_open(fast.id));
  TEST_ASSERT_EQUAL_UINT(0, hub.pending(slow.id));
  TEST_ASSERT_TRUE(hub.front(slow.id).empty());
  TEST_ASSERT_EQUAL_UINT32(1, hub.slow_drops());
  SseClientId dropped[4];
  TEST_ASSERT_EQUAL_UINT(1, hub.take_dropped(dropped, 4));
  TEST_ASSERT_EQUAL_UINT(slow.id, dropped[0]);
  // The fast client received the ninth.
  TEST_ASSERT_EQUAL_UINT(1, hub.pending(fast.id));
}

void test_exactly_eight_pending_is_allowed() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  for (size_t i = 0; i < kSseQueueMessages; ++i) {
    TEST_ASSERT_TRUE(hub.publish("ev", "{\"i\":1}"));
  }
  TEST_ASSERT_TRUE(hub.is_open(a.id));
  TEST_ASSERT_EQUAL_UINT(8, hub.pending(a.id));
  // Draining one makes room again.
  hub.pop(a.id);
  TEST_ASSERT_TRUE(hub.publish("ev", "{\"i\":1}"));
  TEST_ASSERT_TRUE(hub.is_open(a.id));
}

void test_byte_budget_drops_a_slow_client() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const std::string data(1000, 'x');  // ~1 KB frames
  TEST_ASSERT_TRUE(hub.publish("big", data));
  TEST_ASSERT_TRUE(hub.publish("big", data));
  TEST_ASSERT_TRUE(hub.publish("big", data));
  TEST_ASSERT_TRUE(hub.is_open(a.id));
  TEST_ASSERT_TRUE(hub.publish("big", data));  // exceeds kSseQueueBytes
  TEST_ASSERT_FALSE(hub.is_open(a.id));
}

void test_memory_stays_bounded_with_fifo_model() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  SseClientId id = hub.open().id;
  std::deque<std::string> model;
  uint32_t rng = 12345;
  auto rnd = [&]() {
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;
  };
  size_t pushed = 0;
  size_t drops = 0;
  for (int i = 0; i < 20000; ++i) {
    if (!hub.is_open(id)) {  // dropped as slow: start over with a new client
      id = hub.open().id;
      model.clear();
      ++drops;
    }
    if (rnd() % 10 < 5) {
      const std::string data(rnd() % 300 + 1, static_cast<char>('a' + i % 26));
      const size_t before = hub.pending(id);
      hub.publish("e", data);
      if (hub.is_open(id)) {
        model.push_back(frame_of("e", data));
        TEST_ASSERT_EQUAL_UINT(before + 1, hub.pending(id));
      } else {
        TEST_ASSERT_EQUAL_UINT(kSseQueueMessages, before);
      }
      ++pushed;
    } else if (!model.empty()) {
      TEST_ASSERT_EQUAL_STRING(model.front().c_str(), next(hub, id).c_str());
      model.pop_front();
    }
    TEST_ASSERT_TRUE(hub.pending(id) <= kSseQueueMessages);
  }
  TEST_ASSERT_TRUE(pushed > 5000);
  TEST_ASSERT_TRUE(drops > 0);
}

void test_fifo_survives_compaction() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  // 600-byte frames: two fit, popping the first frees room only after the
  // arena is compacted.
  const std::string d(560, 'z');
  for (int round = 0; round < 50; ++round) {
    TEST_ASSERT_TRUE(hub.publish("e", d + std::to_string(round)));
    TEST_ASSERT_TRUE(hub.publish("e", d + "-" + std::to_string(round)));
    TEST_ASSERT_TRUE(hub.is_open(a.id));
    TEST_ASSERT_EQUAL_STRING(
        frame_of("e", d + std::to_string(round)).c_str(), next(hub, a.id).c_str());
    TEST_ASSERT_EQUAL_STRING(
        frame_of("e", d + "-" + std::to_string(round)).c_str(),
        next(hub, a.id).c_str());
  }
}

void test_pop_and_front_on_empty_or_unknown() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  hub.pop(a.id);
  hub.pop(777);
  TEST_ASSERT_TRUE(hub.front(a.id).empty());
  TEST_ASSERT_TRUE(hub.front(777).empty());
  TEST_ASSERT_EQUAL_UINT(0, hub.pending(777));
}

void test_ping_every_15_seconds() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  TEST_ASSERT_EQUAL_UINT64(kSsePingIntervalUs, hub.next_due_us());
  hub.tick();
  TEST_ASSERT_EQUAL_UINT(0, hub.pending(a.id));
  clk.advance_us(kSsePingIntervalUs - 1);
  hub.tick();
  TEST_ASSERT_EQUAL_UINT(0, hub.pending(a.id));
  clk.advance_us(1);
  hub.tick();
  TEST_ASSERT_EQUAL_STRING("event: ping\ndata: {}\n\n", next(hub, a.id).c_str());
  TEST_ASSERT_EQUAL_STRING("event: ping\ndata: {}\n\n", next(hub, b.id).c_str());
  TEST_ASSERT_EQUAL_UINT64(clk.now_us() + kSsePingIntervalUs, hub.next_due_us());
  hub.tick();  // same instant: no second ping
  TEST_ASSERT_EQUAL_UINT(0, hub.pending(a.id));
  // A long stall yields one ping, not a burst.
  clk.advance_us(100 * 1'000'000ull);
  hub.tick();
  TEST_ASSERT_EQUAL_UINT(1, hub.pending(a.id));
}

// Same ping timeline from clocks that start where 32 bit milliseconds and
// signed 64 bit microseconds wrap.
void test_ping_timeline_across_clock_boundaries() {
  for (uint64_t start : {uint64_t{0}, (1ull << 32) * 1000ull - 20'000'000ull,
                         (1ull << 63) - 20'000'000ull}) {
    fakes::FakeClock clk;
    clk.advance_us(start);
    SseHub hub(clk);
    const SseOpen a = hub.open();
    TEST_ASSERT_EQUAL_UINT64(start + kSsePingIntervalUs, hub.next_due_us());
    for (int i = 1; i <= 4; ++i) {  // pings at 15, 30, 45, 60 s
      clk.advance_us(kSsePingIntervalUs - 1);
      hub.tick();
      TEST_ASSERT_EQUAL_UINT(0, hub.pending(a.id));
      clk.advance_us(1);
      hub.tick();
      TEST_ASSERT_EQUAL_STRING("event: ping\ndata: {}\n\n",
                               next(hub, a.id).c_str());
      TEST_ASSERT_EQUAL_UINT64(clk.now_us() + kSsePingIntervalUs,
                               hub.next_due_us());
    }
  }
}

void test_ping_to_a_stalled_client_drops_it() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  for (int i = 0; i < 8; ++i) {
    clk.advance_us(kSsePingIntervalUs);
    hub.tick();
  }
  TEST_ASSERT_TRUE(hub.is_open(a.id));
  clk.advance_us(kSsePingIntervalUs);
  hub.tick();  // the ninth ping finds a full queue
  TEST_ASSERT_FALSE(hub.is_open(a.id));
}

void test_event_helpers_ota_net() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  TEST_ASSERT_TRUE(publish_ota(hub, OtaState::Receiving, 42));
  TEST_ASSERT_EQUAL_STRING(
      "event: ota\ndata: {\"state\":\"receiving\",\"percent\":42}\n\n",
      next(hub, a.id).c_str());
  TEST_ASSERT_TRUE(publish_ota(hub, OtaState::Failed, 0));
  TEST_ASSERT_EQUAL_STRING(
      "event: ota\ndata: {\"state\":\"failed\",\"percent\":0}\n\n",
      next(hub, a.id).c_str());

  NetSnapshot n;
  n.sta_up = true;
  n.rssi = -61;
  const uint8_t ip[4] = {10, 0, 2, 15};
  std::memcpy(&n.ip4, ip, 4);
  n.mqtt = true;
  TEST_ASSERT_TRUE(publish_net(hub, n));
  TEST_ASSERT_EQUAL_STRING(
      "event: net\ndata: {\"ip\":\"10.0.2.15\",\"rssi\":-61,\"mqtt\":true,"
      "\"ap\":false}\n\n",
      next(hub, a.id).c_str());
  n = NetSnapshot{};
  n.ap = true;
  TEST_ASSERT_TRUE(publish_net(hub, n));
  TEST_ASSERT_EQUAL_STRING(
      "event: net\ndata: {\"mqtt\":false,\"ap\":true}\n\n",
      next(hub, a.id).c_str());
}

void test_event_helper_log_escapes_and_stays_one_frame() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  LogLine l;
  l.seq = 17;
  l.t_us = 2'345'678;
  l.level = LogLevel::Warn;
  l.text = "line1\nline2\r\n\"q\"\ttab\\ \x01 end";
  TEST_ASSERT_TRUE(publish_log(hub, l));
  const std::string f = next(hub, a.id);
  // Exactly one terminating blank line and no raw CR/LF inside the data.
  TEST_ASSERT_TRUE(f.rfind("event: log\ndata: ", 0) == 0);
  TEST_ASSERT_EQUAL_UINT(f.size() - 2, f.find("\n\n"));
  TEST_ASSERT_EQUAL_UINT(f.find('\r'), std::string::npos);
  const std::string data = f.substr(17, f.size() - 19);
  TEST_ASSERT_EQUAL_UINT(data.find('\n'), std::string::npos);
  json::Document d;
  TEST_ASSERT_TRUE(d.parse(data).ok());
  TEST_ASSERT_EQUAL_INT64(17, d.root().get("n").as_int64().value());
  TEST_ASSERT_EQUAL_INT64(2345, d.root().get("t").as_int64().value());
  TEST_ASSERT_TRUE(d.root().get("l").equals("warn"));
  char buf[64];
  d.root().get("m").unescape(buf, sizeof buf);
  TEST_ASSERT_EQUAL_STRING(std::string(l.text).c_str(), buf);
}

void test_event_helper_log_worst_case_fits_a_frame() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  LogLine l;
  l.seq = 4294967295u;
  l.t_us = UINT64_MAX;
  l.level = LogLevel::Debug;
  const std::string ctrl(160, '\x01');  // every byte becomes \u0001
  l.text = ctrl;
  // Worst case may not fit a frame; it must then be refused, never torn.
  const bool ok = publish_log(hub, l);
  if (ok) {
    json::Document d;
    const std::string f(hub.front(a.id));
    TEST_ASSERT_TRUE(d.parse(f.substr(17, f.size() - 19)).ok());
  } else {
    TEST_ASSERT_EQUAL_UINT(0, hub.pending(a.id));
  }
  // A normal 160 character line always fits.
  const std::string normal(160, 'a');
  l.text = normal;
  TEST_ASSERT_TRUE(publish_log(hub, l));
}

// Socket stand-in for the planned-restart flush. A stalled client costs its
// whole timeout per write and then fails.
class FakeWriter final : public ISseWriter {
 public:
  explicit FakeWriter(fakes::FakeClock& clk) : clk_(clk) {}

  bool write(SseClientId id, std::string_view frame,
             uint32_t timeout_us) override {
    ++writes;
    longest_timeout = std::max(longest_timeout, timeout_us);
    if (clk_.now_us() > deadline) late_writes++;
    if (stalled.count(id) != 0) {
      clk_.advance_us(timeout_us);
      return false;
    }
    sent[id].push_back(std::string(frame));
    return true;
  }

  fakes::FakeClock& clk_;
  std::set<SseClientId> stalled;
  std::map<SseClientId, std::vector<std::string>> sent;
  size_t writes = 0;
  uint32_t longest_timeout = 0;
  uint64_t deadline = UINT64_MAX;
  size_t late_writes = 0;
};

void test_finish_flushes_queued_frames_then_sends_reboot_last() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  TEST_ASSERT_TRUE(publish_ota(hub, OtaState::Done, 100));
  TEST_ASSERT_TRUE(publish_cmd(hub, 7, CmdResult::Applied, CmdReason::None));
  FakeWriter w(clk);
  sse_finish_streams(hub, w, clk);
  const std::vector<std::string> want = {
      frame_of("ota", "{\"state\":\"done\",\"percent\":100}"),
      frame_of("cmd", "{\"id\":7,\"ok\":true}"),
      frame_of("reboot", "{}"),
  };
  for (SseClientId id : {a.id, b.id}) {
    TEST_ASSERT_TRUE(w.sent[id] == want);
    TEST_ASSERT_EQUAL_UINT(0, hub.pending(id));
    TEST_ASSERT_TRUE(hub.is_open(id));  // the glue ends the body, then closes
  }
}

void test_finish_with_empty_queues_sends_only_reboot() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  FakeWriter w(clk);
  sse_finish_streams(hub, w, clk);
  TEST_ASSERT_EQUAL_UINT(1, w.sent[a.id].size());
  TEST_ASSERT_EQUAL_STRING("event: reboot\ndata: {}\n\n",
                           w.sent[a.id][0].c_str());
}

void test_finish_without_clients_writes_nothing() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  FakeWriter w(clk);
  sse_finish_streams(hub, w, clk);
  TEST_ASSERT_EQUAL_UINT(0, w.writes);
}

void test_finish_delivers_reboot_even_to_a_full_queue() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  for (size_t i = 0; i < kSseQueueMessages; ++i) {
    TEST_ASSERT_TRUE(hub.publish("env", "{}"));
  }
  FakeWriter w(clk);
  sse_finish_streams(hub, w, clk);
  TEST_ASSERT_EQUAL_UINT(kSseQueueMessages + 1, w.sent[a.id].size());
  TEST_ASSERT_EQUAL_STRING("event: reboot\ndata: {}\n\n",
                           w.sent[a.id].back().c_str());
  SseClientId dropped[4];
  TEST_ASSERT_EQUAL_UINT(0, hub.take_dropped(dropped, 4));  // not "slow"
}

void test_finish_closes_a_failing_client_and_serves_the_others() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  const SseOpen c = hub.open();
  hub.publish("hvac", "{}");
  FakeWriter w(clk);
  w.stalled.insert(b.id);
  sse_finish_streams(hub, w, clk);
  TEST_ASSERT_TRUE(hub.is_open(a.id));
  TEST_ASSERT_FALSE(hub.is_open(b.id));  // the glue closes it without a chunk
  TEST_ASSERT_TRUE(hub.is_open(c.id));
  TEST_ASSERT_EQUAL_UINT(2, w.sent[a.id].size());
  TEST_ASSERT_EQUAL_UINT(2, w.sent[c.id].size());
  TEST_ASSERT_TRUE(w.sent[b.id].empty());
  // One stalled write ends that client: the others are not delayed by more.
  TEST_ASSERT_EQUAL_UINT64(kSseFinishWriteUs, clk.now_us());
}

void test_finish_stays_inside_the_budget_when_every_client_stalls() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  FakeWriter w(clk);
  for (size_t i = 0; i < kSseMaxClients; ++i) {
    const SseOpen o = hub.open();
    w.stalled.insert(o.id);
    hub.publish("hvac", "{}");
  }
  w.deadline = kSseFinishBudgetUs;
  sse_finish_streams(hub, w, clk);
  TEST_ASSERT_TRUE(clk.now_us() <= kSseFinishBudgetUs);
  TEST_ASSERT_EQUAL_UINT(0, w.late_writes);
  TEST_ASSERT_TRUE(w.longest_timeout <= kSseFinishWriteUs);
  TEST_ASSERT_EQUAL_UINT(0, hub.client_count());
}

// A writer that is slow but not failing (each write eats 90 ms): the budget
// ends the flush, and what was not delivered closes the stream.
void test_finish_gives_up_at_the_deadline_and_closes_the_rest() {
  class Slow final : public ISseWriter {
   public:
    explicit Slow(fakes::FakeClock& c) : clk(c) {}
    bool write(SseClientId, std::string_view, uint32_t timeout_us) override {
      TEST_ASSERT_TRUE(timeout_us > 0);
      TEST_ASSERT_TRUE(clk.now_us() + timeout_us <= kSseFinishBudgetUs);
      clk.advance_us(90'000);
      ++writes;
      return true;
    }
    fakes::FakeClock& clk;
    size_t writes = 0;
  };
  fakes::FakeClock clk;
  SseHub hub(clk);
  const SseOpen a = hub.open();
  for (int i = 0; i < 6; ++i) hub.publish("env", "{}");
  Slow w(clk);
  sse_finish_streams(hub, w, clk);
  TEST_ASSERT_TRUE(clk.now_us() <= kSseFinishBudgetUs + 90'000);
  TEST_ASSERT_TRUE(w.writes >= 3 && w.writes < 7);
  TEST_ASSERT_FALSE(hub.is_open(a.id));  // reboot frame never went out
}

void test_finish_clock_boundaries() {
  for (uint64_t start : {uint64_t{0}, (1ull << 32) * 1000ull - 100'000ull,
                         (1ull << 63) - 100'000ull}) {
    fakes::FakeClock clk;
    clk.advance_us(start);
    SseHub hub(clk);
    const SseOpen a = hub.open();
    hub.publish("ota", "{}");
    FakeWriter w(clk);
    sse_finish_streams(hub, w, clk);
    TEST_ASSERT_EQUAL_UINT(2, w.sent[a.id].size());
  }
}

void test_open_ids_lists_open_clients() {
  fakes::FakeClock clk;
  SseHub hub(clk);
  SseClientId ids[kSseMaxClients];
  TEST_ASSERT_EQUAL_UINT(0, hub.open_ids(ids, kSseMaxClients));
  const SseOpen a = hub.open();
  const SseOpen b = hub.open();
  hub.close(a.id);
  TEST_ASSERT_EQUAL_UINT(1, hub.open_ids(ids, kSseMaxClients));
  TEST_ASSERT_EQUAL_UINT(b.id, ids[0]);
  TEST_ASSERT_EQUAL_UINT(0, hub.open_ids(ids, 0));
}

}  // namespace

void run_sse_tests() {
  RUN_TEST(test_frame_format);
  RUN_TEST(test_frame_rejects_bad_names_and_data);
  RUN_TEST(test_frame_capacity_boundary);
  RUN_TEST(test_open_close_and_ids);
  RUN_TEST(test_fourth_client_evicts_the_oldest);
  RUN_TEST(test_evicting_after_a_close_picks_the_oldest_remaining);
  RUN_TEST(test_publish_reaches_all_clients_in_order);
  RUN_TEST(test_publish_without_clients_and_invalid_input);
  RUN_TEST(test_send_to_targets_one_client);
  RUN_TEST(test_ninth_message_drops_a_slow_client);
  RUN_TEST(test_exactly_eight_pending_is_allowed);
  RUN_TEST(test_byte_budget_drops_a_slow_client);
  RUN_TEST(test_memory_stays_bounded_with_fifo_model);
  RUN_TEST(test_fifo_survives_compaction);
  RUN_TEST(test_pop_and_front_on_empty_or_unknown);
  RUN_TEST(test_ping_every_15_seconds);
  RUN_TEST(test_ping_timeline_across_clock_boundaries);
  RUN_TEST(test_ping_to_a_stalled_client_drops_it);
  RUN_TEST(test_event_helpers_ota_net);
  RUN_TEST(test_event_helper_log_escapes_and_stays_one_frame);
  RUN_TEST(test_event_helper_log_worst_case_fits_a_frame);
  RUN_TEST(test_open_ids_lists_open_clients);
  RUN_TEST(test_finish_flushes_queued_frames_then_sends_reboot_last);
  RUN_TEST(test_finish_with_empty_queues_sends_only_reboot);
  RUN_TEST(test_finish_without_clients_writes_nothing);
  RUN_TEST(test_finish_delivers_reboot_even_to_a_full_queue);
  RUN_TEST(test_finish_closes_a_failing_client_and_serves_the_others);
  RUN_TEST(test_finish_stays_inside_the_budget_when_every_client_stalls);
  RUN_TEST(test_finish_gives_up_at_the_deadline_and_closes_the_rest);
  RUN_TEST(test_finish_clock_boundaries);
}
