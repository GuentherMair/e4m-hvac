#pragma once

#include <vector>

#include "e4m/system/ports.hpp"

namespace e4m::fakes {

// Records the order of erase/restart calls in one shared log. Each erase
// call (plain or deep) consumes the next entry of `erase_script`, then falls
// back to `erase_ok`.
class SystemFakePorts final : public system::IFactoryErase,
                              public system::IRestart {
 public:
  enum class Call { Erase, EraseDeep, Restart };
  struct Entry {
    Call call;
    RebootReason reason;  // Restart only
  };

  bool erase_ok = true;
  std::vector<bool> erase_script;
  // Called inside every port call (lock-order checks).
  void (*on_call)(void*) = nullptr;
  void* on_call_ctx = nullptr;
  std::vector<Entry> log;

  bool erase_all() override {
    log.push_back({Call::Erase, RebootReason::User});
    return next_erase();
  }

  bool erase_deep() override {
    log.push_back({Call::EraseDeep, RebootReason::User});
    return next_erase();
  }

  void restart(RebootReason reason) override {
    log.push_back({Call::Restart, reason});
    if (on_call != nullptr) on_call(on_call_ctx);
  }

  size_t count(Call c) const {
    size_t n = 0;
    for (const Entry& e : log) n += (e.call == c) ? 1u : 0u;
    return n;
  }

 private:
  bool next_erase() {
    if (on_call != nullptr) on_call(on_call_ctx);
    if (next_ < erase_script.size()) return erase_script[next_++];
    return erase_ok;
  }

  size_t next_ = 0;
};

}  // namespace e4m::fakes
