#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/types.hpp"

namespace e4m::settings {

// Persistent key/value bytes. The NVS glue implements it; tests use a fake.
class IStore {
 public:
  virtual ~IStore() = default;

  // False if the key is missing or unreadable. On true, copies at most `cap`
  // bytes into `buf` and sets *len to the full stored size (> cap: oversized).
  virtual bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) = 0;

  // Replaces the whole value atomically: on false the old value must remain.
  virtual bool write(const char* key, const uint8_t* data, size_t len) = 0;

  // Removes every key (factory reset).
  virtual bool erase_all() = 0;
};

// Told once after each successful, persisted update.
class IChangeSink {
 public:
  virtual ~IChangeSink() = default;
  virtual void on_changed(ConfigGroup group) = 0;
};

}  // namespace e4m::settings
