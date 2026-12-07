#pragma once

#include <cstdint>
#include <vector>

#include "e4m/net/ports.hpp"
#include "e4m/ports.hpp"

namespace e4m::fakes {

// Records every output of the net state machine.
class NetFakeSink final : public net::INetSink {
 public:
  enum class Kind { StaUp, StaDown, ApUp, ApDown, SetupMode };
  struct Ev {
    Kind kind;
    uint32_t ip4 = 0;
    int8_t rssi = 0;
    NetDownReason reason = NetDownReason::Other;
    bool active = false;
    uint64_t expires_at_us = 0;
    uint64_t at_us = 0;
  };

  void sta_up(uint32_t ip4, int8_t rssi) override {
    Ev e{Kind::StaUp};
    e.ip4 = ip4;
    e.rssi = rssi;
    push(e);
  }
  void sta_down(NetDownReason reason) override {
    Ev e{Kind::StaDown};
    e.reason = reason;
    push(e);
  }
  void ap_up() override { push(Ev{Kind::ApUp}); }
  void ap_down() override { push(Ev{Kind::ApDown}); }
  void setup_mode(bool active, uint64_t expires_at_us) override {
    Ev e{Kind::SetupMode};
    e.active = active;
    e.expires_at_us = expires_at_us;
    push(e);
  }

  size_t count(Kind k) const {
    size_t n = 0;
    for (const auto& e : log) n += e.kind == k;
    return n;
  }
  const Ev* last(Kind k) const {
    for (size_t i = log.size(); i-- > 0;)
      if (log[i].kind == k) return &log[i];
    return nullptr;
  }
  void clear() { log.clear(); }

  std::vector<Ev> log;
  const IClock* clock = nullptr;

 private:
  void push(Ev e) {
    if (clock) e.at_us = clock->now_us();
    log.push_back(e);
  }
};

}  // namespace e4m::fakes
