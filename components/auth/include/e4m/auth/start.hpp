#pragma once

#include "e4m/auth/ports.hpp"

namespace e4m::auth {

// Process-wide, stateless and safe to call from any task; nothing to start.
// On a crypto failure ICrypto returns random bytes (fail closed) and logs.
ICrypto& crypto();

// esp_fill_random: true entropy needs Wi-Fi (or BT) running.
IRandom& random();

}  // namespace e4m::auth
