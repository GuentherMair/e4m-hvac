#pragma once

#include <cstdint>

#include "e4m/ports.hpp"
#include "e4m/system/boot_guard.hpp"
#include "e4m/types.hpp"

namespace e4m::system {

// First call after logbus: reads the boot counter in RTC memory, counts
// this boot as unproven and decides Normal or Safe (see BootSupervisor).
// Idempotent; later calls return the same mode.
BootMode begin_boot();
BootMode boot_mode();

// Everything is up: starts the stability window. After 30 s without a reset
// the failure counter is cleared (Normal boots only).
void boot_done();

// Subscribes to SysEvent::RebootReq, SysEvent::FactoryResetReq and
// UiEvent::BtnReset and executes them through the coordinator after the
// minimum delay. Idempotent.
bool start();

// Callable from any task; the action runs later on the esp_timer task.
// A reboot never runs sooner than RebootCoordinator::kMinDelayUs. Posts
// SysEvent::Rebooting when this call changed the schedule.
void request_reboot(RebootReason reason, uint64_t delay_us);

// Erases every persistent setting (settings::factory_reset, with retries
// and a deep NVS erase as the last resort), then reboots. When nothing
// could be erased the device keeps running and posts
// SysEvent::FactoryResetFailed instead.
void request_factory_reset();

// Monotonic microseconds since boot (esp_timer).
const IClock& clock();

}  // namespace e4m::system
