#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "e4m/net/ports.hpp"
#include "e4m/ports.hpp"

namespace e4m::fakes {

// Records every command; tracks whether the AP radio is "running".
class NetFakeWifi final : public net::IWifi {
 public:
  enum class Kind { StartSta, StopSta, StartAp, StopAp, StartScan };
  struct Cmd {
    Kind kind;
    std::string ssid;
    std::string psk;
    uint8_t channel = 0;
    uint64_t at_us = 0;
  };

  void start_sta(std::string_view ssid, std::string_view psk) override {
    push({Kind::StartSta, std::string(ssid), std::string(psk), 0});
  }
  void stop_sta() override { push({Kind::StopSta, {}, {}, 0}); }
  void start_ap(std::string_view ssid, std::string_view psk,
                uint8_t channel) override {
    push({Kind::StartAp, std::string(ssid), std::string(psk), channel});
    ap_running = true;
    ++ap_starts;
  }
  void stop_ap() override {
    push({Kind::StopAp, {}, {}, 0});
    ap_running = false;
  }
  void start_scan() override { push({Kind::StartScan, {}, {}, 0}); }

  size_t count(Kind k) const {
    size_t n = 0;
    for (const auto& c : log) n += c.kind == k;
    return n;
  }
  const Cmd* last(Kind k) const {
    for (size_t i = log.size(); i-- > 0;)
      if (log[i].kind == k) return &log[i];
    return nullptr;
  }
  // Times of every command of a kind (needs `clock`).
  std::vector<uint64_t> times(Kind k) const {
    std::vector<uint64_t> t;
    for (const auto& c : log)
      if (c.kind == k) t.push_back(c.at_us);
    return t;
  }
  void clear() { log.clear(); }

  std::vector<Cmd> log;
  const IClock* clock = nullptr;
  bool ap_running = false;
  uint32_t ap_starts = 0;

 private:
  void push(Cmd c) {
    if (clock) c.at_us = clock->now_us();
    log.push_back(std::move(c));
  }
};

}  // namespace e4m::fakes
