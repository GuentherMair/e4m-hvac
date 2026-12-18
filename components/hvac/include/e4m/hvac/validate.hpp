#pragma once

#include <optional>

#include "e4m/product_events.hpp"

namespace e4m::hvac {

struct VetResult {
  std::optional<CmdReason> reject;  // set: nothing else is meaningful
  SettingsPatch patch;              // setpoint snapped to what the unit holds
};

// Checks a command against the limits and the unit's encoding. Reasons, in
// precedence order: Invalid (empty, bad enum, NaN), Unsupported (HEAT without
// heat), Range. `extended` is the unit's 0.5 C latch; limits.step only takes
// effect once it is on.
VetResult vet_patch(const SettingsPatch& in, const Limits& limits,
                    bool extended);

}  // namespace e4m::hvac
