#include "e4m/system/reboot.hpp"

#include <algorithm>

namespace e4m::system {

namespace {

uint64_t saturating_add(uint64_t a, uint64_t b) {
  return b > UINT64_MAX - a ? UINT64_MAX : a + b;
}

class NoLock final : public ILock {
 public:
  void lock() override {}
  void unlock() override {}
};

class FixedClock final : public IClock {
 public:
  explicit FixedClock(uint64_t now_us) : now_us_(now_us) {}
  uint64_t now_us() const override { return now_us_; }

 private:
  uint64_t now_us_;
};

class Guard {
 public:
  explicit Guard(ILock& l) : l_(l) { l_.lock(); }
  ~Guard() { l_.unlock(); }
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;

 private:
  ILock& l_;
};

uint64_t after(uint64_t now_us, uint64_t gap_us) {
  return saturating_add(now_us, gap_us);
}

}  // namespace

Planned RebootCoordinator::planned(uint64_t now_us) const {
  const uint64_t wait_us = due_us_ > now_us ? due_us_ - now_us : 0;
  const uint64_t ms = wait_us / 1000 + (wait_us % 1000 != 0 ? 1 : 0);
  return Planned{reason_, ms > UINT32_MAX ? UINT32_MAX
                                          : static_cast<uint32_t>(ms)};
}

std::optional<Planned> RebootCoordinator::request_reboot(
    RebootReason reason, uint64_t now_us, uint64_t delay_us) {
  if (phase_ != Phase::Idle && phase_ != Phase::Reboot) return std::nullopt;
  const uint64_t due = saturating_add(now_us, std::max(delay_us, kMinDelayUs));
  if (phase_ == Phase::Reboot && due >= due_us_) return std::nullopt;
  phase_ = Phase::Reboot;
  due_us_ = due;
  reason_ = reason;
  return planned(now_us);
}

std::optional<Planned> RebootCoordinator::request_factory_reset(
    uint64_t now_us) {
  if (phase_ != Phase::Idle && phase_ != Phase::Reboot &&
      phase_ != Phase::Reset) {
    return std::nullopt;
  }
  const uint64_t due = saturating_add(now_us, kMinDelayUs);
  if (phase_ == Phase::Reset && due >= due_us_) return std::nullopt;
  phase_ = Phase::Reset;
  due_us_ = due;
  reason_ = RebootReason::FactoryReset;
  return planned(now_us);
}

SysAction RebootCoordinator::tick(uint64_t now_us) {
  switch (phase_) {
    case Phase::Reboot:
      if (now_us < due_us_) return SysAction::None;
      phase_ = Phase::Done;
      return SysAction::DoReboot;
    case Phase::Reset:
      if (now_us < due_us_) return SysAction::None;
      attempts_ = 1;
      phase_ = Phase::Erasing;
      return SysAction::DoErase;
    case Phase::EraseRetry:
      if (now_us < due_us_) return SysAction::None;
      ++attempts_;
      phase_ = Phase::Erasing;
      return SysAction::DoErase;
    case Phase::DeepWait:
      if (now_us < due_us_) return SysAction::None;
      phase_ = Phase::DeepErasing;
      return SysAction::DoEraseDeep;
    case Phase::EraseOk:
      phase_ = Phase::Done;
      return SysAction::DoReboot;
    case Phase::Failed:
      phase_ = Phase::Idle;
      attempts_ = 0;
      return SysAction::ResetFailed;
    case Phase::Erasing:
    case Phase::DeepErasing:
    case Phase::Idle:
    case Phase::Done:
      break;
  }
  return SysAction::None;
}

void RebootCoordinator::erase_done(bool ok, uint64_t now_us) {
  if (phase_ == Phase::Erasing) {
    if (ok) {
      phase_ = Phase::EraseOk;
    } else if (attempts_ < kEraseAttempts) {
      phase_ = Phase::EraseRetry;
      due_us_ = after(now_us, kEraseRetryGapUs);
    } else {
      phase_ = Phase::DeepWait;
      due_us_ = after(now_us, kEraseRetryGapUs);
    }
  } else if (phase_ == Phase::DeepErasing) {
    phase_ = ok ? Phase::EraseOk : Phase::Failed;
  }
}

namespace {

// One loop for both flavours: `lock` guards `c` between steps only.
DispatchResult drive(RebootCoordinator& c, ILock& lock, const IClock& clock,
                     IFactoryErase& erase, IRestart& restart) {
  DispatchResult out;
  for (;;) {
    SysAction a;
    RebootReason reason;
    {
      Guard g(lock);
      a = c.tick(clock.now_us());
      reason = c.reason();
    }
    if (a == SysAction::None) return out;
    out.ran = true;
    switch (a) {
      case SysAction::DoErase:
      case SysAction::DoEraseDeep: {
        const bool ok = a == SysAction::DoErase ? erase.erase_all()
                                                : erase.erase_deep();
        Guard g(lock);
        c.erase_done(ok, clock.now_us());
        break;
      }
      case SysAction::DoReboot:
        restart.restart(reason);
        break;
      case SysAction::ResetFailed:
        out.reset_failed = true;
        break;
      case SysAction::None:
        break;
    }
  }
}

}  // namespace

DispatchResult RebootCoordinator::dispatch(uint64_t now_us,
                                           IFactoryErase& erase,
                                           IRestart& restart) {
  NoLock lock;
  return drive(*this, lock, FixedClock(now_us), erase, restart);
}

std::optional<uint64_t> RebootCoordinator::due_us() const {
  switch (phase_) {
    case Phase::Reboot:
    case Phase::Reset:
    case Phase::EraseRetry:
    case Phase::DeepWait:
      return due_us_;
    case Phase::EraseOk:
    case Phase::Failed:
      return 0;
    case Phase::Erasing:
    case Phase::DeepErasing:
    case Phase::Idle:
    case Phase::Done:
      break;
  }
  return std::nullopt;
}

std::optional<Planned> SysCoordinator::request_reboot(RebootReason reason,
                                                      uint64_t now_us,
                                                      uint64_t delay_us) {
  Guard g(lock_);
  return c_.request_reboot(reason, now_us, delay_us);
}

std::optional<Planned> SysCoordinator::request_factory_reset(uint64_t now_us) {
  Guard g(lock_);
  return c_.request_factory_reset(now_us);
}

DispatchResult SysCoordinator::run_due(const IClock& clock,
                                       IFactoryErase& erase,
                                       IRestart& restart) {
  return drive(c_, lock_, clock, erase, restart);
}

std::optional<uint64_t> SysCoordinator::due_us() {
  Guard g(lock_);
  return c_.due_us();
}

}  // namespace e4m::system
