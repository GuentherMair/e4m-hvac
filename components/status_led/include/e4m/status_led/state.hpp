#pragma once

#include <cstdint>

namespace e4m::status_led {

// Declaration order is priority order: the first set state wins.
enum class State : uint8_t {
  OtaInProgress,
  ResetArmed,
  SetupMode,
  WifiConnecting,
  HvacLinkDown,
  AllUp,
  Error,
};

inline constexpr uint8_t kStateCount = 7;

class StateSet {
 public:
  constexpr StateSet() = default;

  static constexpr StateSet from_bits(uint8_t bits) {
    return StateSet(static_cast<uint8_t>(bits & kAll));
  }
  constexpr StateSet with(State s) const { return StateSet(bits_ | bit(s)); }
  constexpr bool has(State s) const { return (bits_ & bit(s)) != 0; }
  constexpr uint8_t bits() const { return bits_; }
  constexpr bool empty() const { return bits_ == 0; }

 private:
  static constexpr uint8_t kAll = 0x7F;

  constexpr explicit StateSet(uint8_t bits) : bits_(bits) {}
  static constexpr uint8_t bit(State s) {
    return static_cast<uint8_t>(1u << static_cast<uint8_t>(s));
  }

  uint8_t bits_ = 0;
};

}  // namespace e4m::status_led
