#pragma once

#include <cstdint>

#include <unity.h>

#include "e4m/net/net_state.hpp"
#include "e4m/ports.hpp"
#include "e4m/types.hpp"
#include "fake_clock.hpp"
#include "net_fake_random.hpp"
#include "net_fake_sink.hpp"
#include "net_fake_wifi.hpp"

namespace nettest {

using namespace e4m::net;
using e4m::NetDownReason;
using W = e4m::fakes::NetFakeWifi::Kind;
using S = e4m::fakes::NetFakeSink::Kind;

constexpr uint64_t kSec = 1000000ull;
constexpr uint64_t kMin = 60 * kSec;
constexpr uint32_t kIp = 0x0100A8C0;

inline const Mac kMac{0x24, 0x6F, 0x28, 0xAB, 0xCD, 0xEF};

inline NetConfig creds(bool admin = true) { return {"home", "secret123", admin}; }
inline NetConfig no_creds(bool admin) { return {"", "", admin}; }

// Wires a state machine to fakes and emulates the glue's timer: advance()
// wakes the machine at every next_due_us() on the way.
struct Rig {
  e4m::fakes::FakeClock clock;
  e4m::fakes::NetFakeWifi wifi;
  e4m::fakes::NetFakeSink sink;
  e4m::fakes::NetScriptedRandom rng{200};  // 200 % 401: jitter factor 1.0
  NetStateMachine net;

  Rig() : net(clock, wifi, sink, rng) {
    wifi.clock = &clock;
    sink.clock = &clock;
  }

  uint64_t now() const { return clock.now_us(); }

  void advance(uint64_t us) {
    const uint64_t target = now() + us;
    for (int guard = 0;; ++guard) {
      TEST_ASSERT_TRUE_MESSAGE(guard < 1000000, "tick loop does not progress");
      const uint64_t due = net.next_due_us();
      if (due > target) break;
      if (due > now()) clock.advance_us(due - now());
      net.tick();
    }
    if (target > now()) clock.advance_us(target - now());
    net.tick();
  }

  void advance_to_next_due() { advance(net.next_due_us() - now()); }

  void wait_for_attempt() {
    for (int guard = 0; !net.connect_outstanding(); ++guard) {
      TEST_ASSERT_TRUE_MESSAGE(guard < 1000, "no connect attempt");
      advance_to_next_due();
    }
  }

  void connect_ok(uint32_t ip = kIp, int8_t rssi = -55) {
    wait_for_attempt();
    net.on_sta_connected();
    net.on_got_ip(ip, rssi);
  }

  // Every attempt fails at once with `reason`, for `duration`.
  void run_failing(uint64_t duration, NetDownReason reason) {
    const uint64_t end = now() + duration;
    for (int guard = 0; now() < end; ++guard) {
      TEST_ASSERT_TRUE_MESSAGE(guard < 1000000, "run_failing stuck");
      if (net.connect_outstanding()) net.on_sta_disconnected(reason);
      uint64_t due = net.next_due_us();
      if (due > end) due = end;
      advance(due > now() ? due - now() : 0);
    }
  }

  size_t n(W k) const { return wifi.count(k); }
  size_t n(S k) const { return sink.count(k); }
};

}  // namespace nettest
