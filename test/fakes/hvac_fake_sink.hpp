#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "e4m/hvac/ports.hpp"
#include "e4m/ports.hpp"

namespace e4m::fakes {

// Records every output of the hvac state machine with the time it happened.
class HvacFakeSink final : public hvac::IHvacSink {
 public:
  struct LinkEv {
    uint64_t t;
    bool up;
  };
  struct SettingsEv {
    uint64_t t;
    HvacSettings s;
  };
  struct StatusEv {
    uint64_t t;
    HvacStatus s;
  };
  struct ResultEv {
    uint64_t t;
    HvacCmdResult r;
  };
  struct PacketEv {
    uint64_t t;
    HvacPacket p;
  };
  struct ExtendedEv {
    uint64_t t;
    bool on;
    size_t settings_seen;  // settings events published before this call
  };

  void link(bool connected) override { links.push_back({now(), connected}); }
  void settings(const HvacSettings& s) override {
    settings_log.push_back({now(), s});
  }
  void status(const HvacStatus& s) override {
    status_log.push_back({now(), s});
  }
  void cmd_result(const HvacCmdResult& r) override {
    results.push_back({now(), r});
  }
  void packet(const HvacPacket& p) override { packets.push_back({now(), p}); }
  void extended_temp(bool on) override {
    // Index of the settings event that follows the latch announcement.
    extended_log.push_back({now(), on, settings_log.size()});
  }

  size_t results_for(uint32_t id) const {
    size_t n = 0;
    for (const auto& r : results) n += r.r.cmd_id == id;
    return n;
  }
  const ResultEv* result_of(uint32_t id) const {
    for (const auto& r : results) {
      if (r.r.cmd_id == id) return &r;
    }
    return nullptr;
  }
  size_t link_ups() const {
    size_t n = 0;
    for (const auto& l : links) n += l.up;
    return n;
  }
  size_t link_downs() const { return links.size() - link_ups(); }

  std::vector<LinkEv> links;
  std::vector<SettingsEv> settings_log;
  std::vector<StatusEv> status_log;
  std::vector<ResultEv> results;
  std::vector<PacketEv> packets;
  std::vector<ExtendedEv> extended_log;
  const IClock* clock = nullptr;

 private:
  uint64_t now() const { return clock ? clock->now_us() : 0; }
};

}  // namespace e4m::fakes
