#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/api/router.hpp"
#include "e4m/net/net_state.hpp"
#include "e4m/net/scan.hpp"
#include "e4m/types.hpp"

// PLATFORM ports the glue implements. Product ports: product_ports.hpp.
namespace e4m::api {

// Setup mode as the net state machine sees it (setup.md "Setup mode").
class ISetupMode : public ISetupState {
 public:
  // setup_active(): setup mode is on (the router adds the AP check).
  // Called after POST /api/setup was stored; the glue forwards it to
  // NetStateMachine::on_setup_saved(). Views are valid for the call only.
  virtual void on_setup_saved(const net::NetConfig& cfg) = 0;
  // The stored admin record is unusable (corrupt, newer schema): setup mode
  // opens only through the button, the UI says so.
  virtual bool auth_fault() const { return false; }
};

// The glue runs every request under its locks. A handler that is about to do
// long CPU work (PBKDF2) gives them up for the duration, then takes them back
// and must re-check whatever it decided before.
class IRequestLocks {
 public:
  virtual ~IRequestLocks() = default;
  virtual void release() = 0;
  virtual void reacquire() = 0;
};

class UnlockScope {
 public:
  explicit UnlockScope(IRequestLocks* locks) : locks_(locks) {
    if (locks_ != nullptr) locks_->release();
  }
  ~UnlockScope() {
    if (locks_ != nullptr) locks_->reacquire();
  }
  UnlockScope(const UnlockScope&) = delete;
  UnlockScope& operator=(const UnlockScope&) = delete;

 private:
  IRequestLocks* locks_;
};

class IWifiScan {
 public:
  static constexpr size_t kRawMax = 48;
  virtual ~IWifiScan() = default;
  // Begins an asynchronous scan; false if the driver refused.
  virtual bool start() = 0;
  virtual bool running() const = 0;
  // Copies the last completed scan (raw driver entries) into out.
  virtual size_t results(net::RawScanEntry* out, size_t cap) = 0;
};

// Same order and values as logbus::Level; api does not depend on logbus.
enum class LogLevel : uint8_t { Error = 0, Warn = 1, Info = 2, Debug = 3 };

struct LogLine {
  uint32_t seq = 0;
  uint64_t t_us = 0;
  LogLevel level = LogLevel::Info;
  std::string_view text;
};

class ILogVisitor {
 public:
  virtual ~ILogVisitor() = default;
  virtual void on_line(const LogLine& line) = 0;
};

class ILogSource {
 public:
  virtual ~ILogSource() = default;
  // 0 before the first line.
  virtual uint32_t newest_seq() const = 0;
  // Lines with seq > since (wrap-safe), oldest first.
  virtual void snapshot(uint32_t since, ILogVisitor& visitor) const = 0;
};

struct DebugState {
  bool mqtt_log = false;
  bool packets = false;
  LogLevel log_level = LogLevel::Info;
};
struct DebugPatch {
  std::optional<bool> mqtt_log;
  std::optional<bool> packets;
  std::optional<LogLevel> log_level;
};

// Runtime-only toggles; nothing here is persisted.
class IDebugControl {
 public:
  virtual ~IDebugControl() = default;
  virtual DebugState state() const = 0;
  virtual void apply(const DebugPatch& patch) = 0;
};

// Wraps system::RebootCoordinator (timestamps come from the glue's clock).
class ISystemControl {
 public:
  virtual ~ISystemControl() = default;
  // The reply must be flushed first: the glue enforces a minimum delay.
  virtual void request_reboot(RebootReason reason, uint64_t delay_us) = 0;
  virtual void request_factory_reset() = 0;
};

// Audit trail (logins, setup attempts, password change, reset). Texts are
// fixed words plus the source address: never a secret or client text.
class ILog {
 public:
  virtual ~ILog() = default;
  virtual void line(LogLevel level, std::string_view text) = 0;
};

}  // namespace e4m::api
