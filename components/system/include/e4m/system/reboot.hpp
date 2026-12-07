#pragma once

#include <cstdint>
#include <optional>

#include "e4m/ports.hpp"
#include "e4m/system/ports.hpp"
#include "e4m/types.hpp"

namespace e4m::system {

enum class SysAction : uint8_t {
  None,
  DoErase,      // IFactoryErase::erase_all(); report with erase_done()
  DoEraseDeep,  // IFactoryErase::erase_deep(); report with erase_done()
  DoReboot,
  ResetFailed,  // every erase failed: keep running, tell the user
};

// What a request scheduled, for SysEvent::Rebooting.
struct Planned {
  RebootReason reason;
  uint32_t delay_ms;
};

struct DispatchResult {
  bool ran = false;
  bool reset_failed = false;  // a factory reset gave up: no reboot follows
  explicit operator bool() const { return ran; }
};

// Requests only record a deadline (>= kMinDelayUs, so the HTTP reply can
// flush); the glue polls tick()/dispatch(). Reboots coalesce, earliest wins.
// A factory reset replaces a pending reboot: erase (kEraseAttempts tries,
// then one deep erase), and only after a success the reboot. When nothing
// erased, the device keeps running and tick() returns ResetFailed once.
// Single owner; SysCoordinator adds the locking.
class RebootCoordinator {
 public:
  static constexpr uint64_t kMinDelayUs = 500'000;
  static constexpr uint8_t kEraseAttempts = 3;
  static constexpr uint64_t kEraseRetryGapUs = 200'000;

  // nullopt: ignored or coalesced (the schedule did not change).
  std::optional<Planned> request_reboot(RebootReason reason, uint64_t now_us,
                                        uint64_t delay_us = kMinDelayUs);
  // Restarts with RebootReason::FactoryReset.
  std::optional<Planned> request_factory_reset(uint64_t now_us);

  SysAction tick(uint64_t now_us);
  // The outcome of a DoErase / DoEraseDeep.
  void erase_done(bool ok, uint64_t now_us);

  // Runs every action that is due through the ports, in order (no locking:
  // for one thread, see SysCoordinator::run_due). A failed erase waits for
  // kEraseRetryGapUs, so the retries come with later calls.
  DispatchResult dispatch(uint64_t now_us, IFactoryErase& erase,
                          IRestart& restart);

  bool pending() const {
    return phase_ != Phase::Idle && phase_ != Phase::Done;
  }
  // When the next action becomes due, for arming a one-shot timer.
  std::optional<uint64_t> due_us() const;
  RebootReason reason() const { return reason_; }

 private:
  enum class Phase : uint8_t {
    Idle,
    Reboot,      // waiting for due_us_
    Reset,       // waiting for due_us_
    Erasing,     // DoErase issued, result outstanding
    EraseRetry,  // waiting for due_us_
    DeepWait,    // waiting for due_us_
    DeepErasing,
    EraseOk,     // next tick reboots
    Failed,      // next tick reports
    Done,
  };

  Planned planned(uint64_t now_us) const;

  Phase phase_ = Phase::Idle;
  uint64_t due_us_ = 0;
  uint8_t attempts_ = 0;
  RebootReason reason_ = RebootReason::User;
};

// The coordinator shared by several tasks. `lock` guards its state only and
// is NEVER held while a port runs: the erase takes the settings lock, and
// requests arrive with the api and settings locks already held.
// Lock order of the firmware: api -> settings -> system (this one) -> logbus.
class SysCoordinator {
 public:
  explicit SysCoordinator(ILock& lock) : lock_(lock) {}

  std::optional<Planned> request_reboot(RebootReason reason, uint64_t now_us,
                                        uint64_t delay_us);
  std::optional<Planned> request_factory_reset(uint64_t now_us);

  // Executes what is due. Ports run unlocked; restart may not return.
  DispatchResult run_due(const IClock& clock, IFactoryErase& erase,
                         IRestart& restart);

  std::optional<uint64_t> due_us();

 private:
  ILock& lock_;
  RebootCoordinator c_;
};

}  // namespace e4m::system
