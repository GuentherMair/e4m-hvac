#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "e4m/settings/ports.hpp"

namespace e4m::settings {

// Store of the firmware's SAFE MODE: every group reads as its defaults, except
// `keep_key` (the admin password record), which is read from `backing` so a
// crash loop never reopens the unauthenticated setup. Writes live in RAM only
// (first-run setup and OTA still work), the real storage is never written.
// erase_all() clears the RAM and passes through to `backing`: the user's way
// out of a broken configuration. Fixed capacity, no heap.
class VolatileStore final : public IStore {
 public:
  static constexpr size_t kSlots = 8;
  static constexpr size_t kMaxKey = 15;
  static constexpr size_t kMaxBlob = 320;  // above every group's blob

  // `backing` may be null: erase_all() then reports failure. `keep_key`
  // may be null: nothing is read through.
  VolatileStore(IStore* backing, const char* keep_key = nullptr)
      : backing_(backing), keep_key_(keep_key) {}

  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override;
  bool write(const char* key, const uint8_t* data, size_t len) override;
  bool erase_all() override;

 private:
  struct Slot {
    bool used = false;
    char key[kMaxKey + 1] = {};
    uint16_t len = 0;
    std::array<uint8_t, kMaxBlob> data{};
  };

  Slot* find(const char* key);

  IStore* backing_;
  const char* keep_key_;
  std::array<Slot, kSlots> slots_{};
};

}  // namespace e4m::settings
