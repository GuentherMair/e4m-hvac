#pragma once

namespace e4m::board {

// Legacy pin assignments, still to verify on the device (phase 3).
constexpr int kHvacRxPin = 2;   // verified: heat pump link
constexpr int kHvacTxPin = 1;   // verified: heat pump link
constexpr int kI2cSdaPin = 38;  // to verify
constexpr int kI2cSclPin = 39;  // to verify
constexpr int kLedPin = 35;     // to verify: WS2812
constexpr int kButtonPin = 41;  // to verify: active low

}  // namespace e4m::board
