#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "e4m/net/naming.hpp"

namespace e4m::net {

constexpr size_t kScanMaxEntries = 20;
constexpr uint64_t kScanMinIntervalUs = 5ull * 1000000ull;

// One access point as the driver reports it. The SSID is length-delimited
// raw bytes: it may hold anything, including NULs.
struct RawScanEntry {
  std::array<uint8_t, 32> ssid{};
  uint8_t ssid_len = 0;
  int8_t rssi = 0;
  bool secure = false;
};

struct ScanEntry {
  Text<32> ssid;
  int8_t rssi = 0;
  bool secure = false;
};

struct ScanResult {
  std::array<ScanEntry, kScanMaxEntries> items;
  uint8_t count = 0;
};

// Drops hidden, empty and non-UTF-8 / control-character SSIDs, collapses
// duplicates (strongest wins) and keeps the 20 strongest, RSSI descending.
ScanResult process_scan(const RawScanEntry* raw, size_t count);

// At most one scan per kScanMinIntervalUs.
class ScanLimiter {
 public:
  bool try_start(uint64_t now_us);
  // 0 when a scan may start now.
  uint64_t retry_after_us(uint64_t now_us) const;
  void reset() { started_ = false; }

 private:
  bool started_ = false;
  uint64_t last_us_ = 0;
};

}  // namespace e4m::net
