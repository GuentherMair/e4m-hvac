#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// Every protocol timer in one table. The 1000/2000 ms values are the
// conservative legacy ones, not proven minimums: tune here on hardware.
namespace e4m::hvac::timing {

constexpr uint64_t kUsPerMs = 1000;

constexpr uint32_t kMinSendGapMs = 1000;  // last send -> set / remote packet
constexpr uint32_t kInfoGapMs = 2000;     // last send -> info request
constexpr uint32_t kReplyTimeoutMs = 1500;
constexpr uint32_t kSilenceLostMs = 10000;  // no valid frame at all
constexpr uint8_t kMissesLost = 3;          // consecutive unanswered requests

constexpr uint32_t kConnectSettleMs = 1000;
constexpr uint32_t kConnectWaitMs = 1500;
constexpr std::array<uint32_t, 5> kBackoffMs{{2000, 5000, 10000, 30000, 60000}};
constexpr uint32_t kBaudPrimary = 2400;
constexpr uint32_t kBaudFallback = 9600;
// Attempts at the preferred baud before the other one is tried.
constexpr uint32_t kAttemptsBeforeFallback = 2;

constexpr uint32_t kRemoteRefreshMs = 30000;
// Spacing of value-change sends, so a chatty sensor cannot starve polling.
constexpr uint32_t kRemoteChangeMinMs = 5000;
constexpr uint32_t kRemoteTimeoutDefaultS = 300;
constexpr uint32_t kStatusKeepaliveMs = 60000;

constexpr size_t kQueueDepth = 8;
constexpr uint8_t kSendTries = 2;         // first send plus one retry
constexpr uint8_t kMismatchResends = 2;   // after a read-back mismatch
constexpr uint8_t kReadbackTries = 3;     // unanswered read-back requests

}  // namespace e4m::hvac::timing
