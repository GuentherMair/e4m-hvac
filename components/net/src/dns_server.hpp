#pragma once

namespace e4m::net::detail {

// Wildcard DNS on UDP/53, only while enabled (the setup AP is up).
// One persistent task; enable()/disable() never block.
bool dns_task_start();
void dns_enable();
void dns_disable();

}  // namespace e4m::net::detail
