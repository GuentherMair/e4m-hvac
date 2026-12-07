#pragma once

namespace e4m::net::detail {

// mDNS `<hostname>.local` + `_http._tcp` on port 80. Idempotent; the first
// call initialises the responder (it follows the netif by itself).
void mdns_apply(const char* hostname);

// SNTP against `server`; empty stops it. Posts SYS_TIME_SYNCED per sync.
void sntp_apply(const char* server);

}  // namespace e4m::net::detail
