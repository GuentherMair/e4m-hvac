#pragma once

#include <cstdint>

namespace e4m::ui_button::timing {

// Microseconds. Hold marks count from the first pressed sample.
inline constexpr uint64_t kDebounceUs = 30'000;
// Shorter presses are dropped; no event can fire below kSetupHoldUs anyway.
inline constexpr uint64_t kMinPressUs = 50'000;
inline constexpr uint64_t kSetupHoldUs = 3'000'000;
inline constexpr uint64_t kResetHoldUs = 10'000'000;

}  // namespace e4m::ui_button::timing
