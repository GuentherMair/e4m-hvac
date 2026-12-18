#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "e4m/api/ports.hpp"
#include "e4m/api/platform_state.hpp"
#include "e4m/mqtt_link/ca_port.hpp"
#include "e4m/product_api/ports.hpp"
#include "e4m/product_api/state.hpp"
#include "e4m/ports.hpp"
#include "e4m/system/reboot.hpp"

namespace e4m::fakes {

class ApiFakeSetup final : public api::ISetupMode {
 public:
  struct Saved {
    std::string ssid;
    std::string psk;
    bool admin_password_set;
  };
  bool active = false;
  bool fault = false;
  std::vector<Saved> saved;

  bool setup_active() const override { return active; }
  bool auth_fault() const override { return fault; }
  void on_setup_saved(const net::NetConfig& cfg) override {
    saved.push_back({std::string(cfg.ssid), std::string(cfg.psk),
                     cfg.admin_password_set});
  }
};

class ApiFakeWifi final : public api::IWifiScan {
 public:
  bool start_ok = true;
  bool is_running = false;
  unsigned start_calls = 0;
  std::vector<net::RawScanEntry> entries;

  bool start() override {
    ++start_calls;
    return start_ok;
  }
  bool running() const override { return is_running; }
  size_t results(net::RawScanEntry* out, size_t cap) override {
    size_t n = 0;
    for (; n < entries.size() && n < cap; ++n) out[n] = entries[n];
    return n;
  }

  static net::RawScanEntry entry(std::string_view ssid, int8_t rssi,
                                 bool secure = true) {
    net::RawScanEntry e;
    e.ssid_len = static_cast<uint8_t>(ssid.size() < 32 ? ssid.size() : 32);
    for (size_t i = 0; i < e.ssid_len; ++i) {
      e.ssid[i] = static_cast<uint8_t>(ssid[i]);
    }
    e.rssi = rssi;
    e.secure = secure;
    return e;
  }
};

class ApiFakeLogs final : public api::ILogSource {
 public:
  struct Line {
    uint32_t seq;
    uint64_t t_us;
    api::LogLevel level;
    std::string text;
  };
  std::vector<Line> lines;

  void add(std::string_view text, api::LogLevel level = api::LogLevel::Info,
           uint64_t t_us = 1000) {
    const uint32_t seq = newest_seq() + 1;
    lines.push_back({seq, t_us, level, std::string(text)});
  }
  uint32_t newest_seq() const override {
    return lines.empty() ? 0 : lines.back().seq;
  }
  void snapshot(uint32_t since, api::ILogVisitor& v) const override {
    for (const Line& l : lines) {
      if (static_cast<int32_t>(l.seq - since) > 0) {
        v.on_line(api::LogLine{l.seq, l.t_us, l.level, l.text});
      }
    }
  }
};

class ApiFakeDebug final : public api::IDebugControl {
 public:
  api::DebugState current;
  unsigned apply_calls = 0;

  api::DebugState state() const override { return current; }
  void apply(const api::DebugPatch& p) override {
    ++apply_calls;
    if (p.mqtt_log) current.mqtt_log = *p.mqtt_log;
    if (p.trace) current.trace = *p.trace;
    if (p.log_level) current.log_level = *p.log_level;
  }
};

// The real RebootCoordinator behind the port, as the glue wires it.
class ApiFakeSystem final : public api::ISystemControl {
 public:
  explicit ApiFakeSystem(const IClock& clock) : clock_(clock) {}

  system::RebootCoordinator coordinator;
  unsigned reboot_calls = 0;
  unsigned reset_calls = 0;
  RebootReason last_reason = RebootReason::User;
  uint64_t last_delay_us = 0;

  void request_reboot(RebootReason reason, uint64_t delay_us) override {
    ++reboot_calls;
    last_reason = reason;
    last_delay_us = delay_us;
    coordinator.request_reboot(reason, clock_.now_us(), delay_us);
  }
  void request_factory_reset() override {
    ++reset_calls;
    coordinator.request_factory_reset(clock_.now_us());
  }
  unsigned calls() const { return reboot_calls + reset_calls; }

 private:
  const IClock& clock_;
};

class ApiFakeLog final : public api::ILog {
 public:
  struct Entry {
    api::LogLevel level;
    std::string text;
  };
  std::vector<Entry> entries;
  void line(api::LogLevel level, std::string_view text) override {
    entries.push_back({level, std::string(text)});
  }
  bool contains(std::string_view needle) const {
    for (const Entry& e : entries) {
      if (e.text.find(needle) != std::string::npos) return true;
    }
    return false;
  }
};

class ApiFakeCa final : public mqtt_link::ICaStore {
 public:
  Result result = Result::Ok;
  std::string stored;
  unsigned calls = 0;
  size_t size() const override { return stored.size(); }
  bool has_public() const override { return false; }
  Result store(std::string_view pem) override {
    ++calls;
    if (result == Result::Ok) stored = std::string(pem);
    return result;
  }
};

// The whole document as the glue writes it: product, then platform.
struct ApiStateSnapshot : api::ProductState {
  api::NetSnapshot net;
  api::SysSnapshot sys;
};

class ApiFakeState final : public api::IStateWriter,
                           public api::IStateSource {
 public:
  ApiStateSnapshot snap;
  api::ProductState product() const override { return snap; }
  void write(json::Writer& w) override {
    w.begin_object();
    api::write_product_state(w, snap);
    w.key("net");
    api::write_net(w, snap.net);
    w.key("sys");
    api::write_sys(w, snap.sys);
    w.end_object();
  }
};

class ApiFakeCommands final : public api::ICommandSink {
 public:
  api::Post result = api::Post::Ok;
  uint32_t next = 41;
  std::vector<HvacSetCmd> hvac;
  std::vector<RemoteTempCmd> remote;

  uint32_t next_cmd_id() override { return ++next; }
  api::Post post(const HvacSetCmd& c) override {
    if (result == api::Post::Ok) hvac.push_back(c);
    return result;
  }
  api::Post post(const RemoteTempCmd& c) override {
    if (result == api::Post::Ok) remote.push_back(c);
    return result;
  }
  size_t total() const { return hvac.size() + remote.size(); }
};

}  // namespace e4m::fakes
