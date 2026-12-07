#pragma once

#include <string_view>

#include "e4m/ota/ports.hpp"

namespace e4m::ota {

// Detects a pending-verify image and drives ConfirmPolicy from Sys and Net
// events until it is marked valid, so call this before net starts. The
// 60 s window starts here: it does not depend on SysEvent::BootDone. The
// image is confirmed only once HTTP serves (set_http_serving) and a link or
// setup mode was seen; otherwise a reset rolls it back.
bool start();

// Single upload at a time; used from one task (the HTTP handler).
IOtaWriter& writer();

// Posts SysEvent::OtaStateChanged on the bus.
IOtaStateSink& state_sink();

// Project name of the running image, for ImageHeaderCheck.
std::string_view project_name();

// The running image booted in pending-verify state (decided at start()).
bool pending_verify();

// ConfirmPolicy input owned by the HTTP server glue.
void set_http_serving(bool serving);

// Marks the running image valid now, bypassing the policy.
bool confirm_valid();

}  // namespace e4m::ota
