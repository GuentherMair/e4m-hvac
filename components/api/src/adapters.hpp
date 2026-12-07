#pragma once

#include <atomic>
#include <mutex>

#include "api_internal.hpp"
#include "e4m/api/ports.hpp"
#include "e4m/api/product_ports.hpp"
#include "e4m/api/start.hpp"
#include "e4m/net/start.hpp"
#include "e4m/ports.hpp"
#include "esp_timer.h"

namespace e4m::api::detail {

class EspClock final : public IClock {
 public:
  uint64_t now_us() const override {
    return static_cast<uint64_t>(esp_timer_get_time());
  }
};

// Audit lines go to esp_log (logbus redacts and rings them).
class EspLog final : public ILog {
 public:
  void line(LogLevel level, std::string_view text) override;
};

class EmptyLogSource final : public ILogSource {
 public:
  uint32_t newest_seq() const override { return 0; }
  void snapshot(uint32_t, ILogVisitor&) const override {}
};

class SetupAdapter final : public ISetupMode {
 public:
  explicit SetupAdapter(net::INetControl& net) : net_(net) {}
  bool setup_active() const override { return net_.setup_active(); }
  bool auth_fault() const override { return net_.auth_fault(); }
  // The net actor re-reads the settings the handler just stored.
  void on_setup_saved(const net::NetConfig&) override { net_.setup_saved(); }

 private:
  net::INetControl& net_;
};

class ScanAdapter final : public IWifiScan {
 public:
  explicit ScanAdapter(net::INetControl& net) : net_(net) {}
  bool start() override { return net_.request_scan(); }
  bool running() const override { return net_.scan_running(); }
  size_t results(net::RawScanEntry* out, size_t cap) override {
    return net_.scan_results(out, cap);
  }

 private:
  net::INetControl& net_;
};

// The request runs under the api mutex and the settings lock (taken in that
// order); a handler gives both up around the key derivation.
class RequestLocks final : public IRequestLocks {
 public:
  void release() override {
    unlock_settings();
    unlock_api();
  }
  void reacquire() override {
    lock_api();
    lock_settings();
  }
};

class DebugControl final : public IDebugControl {
 public:
  explicit DebugControl(const DebugHook& hook) : hook_(hook) {}
  DebugState state() const override;
  void apply(const DebugPatch& patch) override;
  void mirror(const DebugPatch& patch);

 private:
  void merge(const DebugPatch& patch);

  DebugHook hook_;
  mutable std::mutex mu_;
  DebugState state_;
};

// ISystemControl over the ONE RebootCoordinator the system glue owns (its
// mutex and esp_timer): requests from REST, OTA, MQTT and the button all
// converge there.
class SystemControl final : public ISystemControl {
 public:
  void request_reboot(RebootReason reason, uint64_t delay_us) override;
  void request_factory_reset() override;
};

class StateSource final : public IStateSource {
 public:
  StateSnapshot snapshot() const override { return read_state(); }
};

// REST command ids count up from 1; MQTT ids live above 0x80000000.
class CommandSink final : public ICommandSink {
 public:
  uint32_t next_cmd_id() override;
  Post post(const HvacSetCmd& cmd) override;
  Post post(const RemoteTempCmd& cmd) override;

 private:
  std::atomic<uint32_t> next_{1};
};

}  // namespace e4m::api::detail
