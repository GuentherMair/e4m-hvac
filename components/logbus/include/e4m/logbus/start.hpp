#pragma once

#include "e4m/logbus/bus.hpp"

namespace e4m::logbus {

using LogBus = Bus<>;

// Hooks esp_log: every line still reaches the original vprintf (serial) and
// is also pushed into the returned Bus. Returns the one shared Bus for the
// program lifetime, nullptr on failure. Idempotent. Call as early as possible.
LogBus* start();

// The Bus is single-owner: the hook pushes under this lock (sinks run under
// it and must not block or log), so snapshot(), add_sink() and remove_sink()
// from any task must hold it too. Not recursive.
void lock();
void unlock();

class Guard {
 public:
  Guard() { lock(); }
  ~Guard() { unlock(); }
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;
};

// Runtime level: filters the Bus and raises or lowers esp_log's default
// level, so Debug lines exist at all. Takes the lock itself.
void set_level(Level level);
Level level();

}  // namespace e4m::logbus
