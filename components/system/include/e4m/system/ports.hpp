#pragma once

#include "e4m/types.hpp"

namespace e4m::system {

// Wipes every persistent setting. Glue logs a failure itself.
class IFactoryErase {
 public:
  virtual ~IFactoryErase() = default;
  // The regular erase (settings facade and the namespaces it forgets).
  virtual bool erase_all() = 0;
  // Last resort once erase_all() kept failing: bring NVS down, erase the
  // whole partition, bring it up again.
  virtual bool erase_deep() = 0;
};

// Restarts the chip. On target this never returns.
class IRestart {
 public:
  virtual ~IRestart() = default;
  virtual void restart(RebootReason reason) = 0;
};

// Mutual exclusion for the coordinator's own state, nothing else.
class ILock {
 public:
  virtual ~ILock() = default;
  virtual void lock() = 0;
  virtual void unlock() = 0;
};

}  // namespace e4m::system
