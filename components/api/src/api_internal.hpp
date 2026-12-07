#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "e4m/api/asset_pack.hpp"
#include "e4m/api/api.hpp"
#include "e4m/api/http.hpp"
#include "e4m/api/snapshot.hpp"
#include "e4m/api/sse.hpp"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

namespace e4m::api::detail {

// Dirty bits the bus handlers set for the SSE task (task notification).
enum SseBit : uint32_t {
  kBitQueue = 1u << 0,   // something in the command queue
  kBitHvac = 1u << 1,
  kBitEnv = 1u << 2,
  kBitNet = 1u << 3,
  kBitOta = 1u << 4,
  kBitState = 1u << 5,   // full `state` (setup mode, limits)
  kBitLimits = 1u << 6,  // reload unit limits from the settings first
  kBitSessions = 1u << 7,  // a session may have died: re-check the streams
  kBitClose = 1u << 8,     // planned reboot: end every stream, take no more
  kBitReopen = 1u << 9,    // the reboot did not happen: take streams again
  kBitUnlock = 1u << 10,   // button hold: lift lockouts (under the api mutex)
};

struct SseOpenReq {
  httpd_req_t* req;  // async copy, owned by the SSE task from now on
  auth::Token token;
};


// The api glue's shared objects.
struct Shared {
  Snapshot* snapshot = nullptr;
  Api* api = nullptr;
  auth::SessionTable* sessions = nullptr;
  AssetPack pack;
  httpd_handle_t server = nullptr;
  SemaphoreHandle_t api_mutex = nullptr;  // Api::handle, sessions, OTA calls
  void (*settings_lock)(void*) = nullptr;
  void (*settings_unlock)(void*) = nullptr;
  void* settings_ctx = nullptr;
  const settings::Settings* settings = nullptr;
};
extern Shared shared;

// Web server (http_server.cpp)
bool http_start();
// SSE sockets are written by the SSE task, outside the httpd request budget.
void stream_fd_add(int fd);
void stream_fd_remove(int fd);

// SSE task (sse.cpp)
bool sse_start(const IClock& clock);
// From the httpd task: hand an authorised EventStream request over.
bool sse_open(httpd_req_t* req, const auth::Token& token);
void sse_mark(uint32_t bits);
void sse_cmd_result(const HvacCmdResult& r);
void sse_set_log_source(ILogSource* logs);

// Bus subscriptions (bus_sub.cpp)
bool subscribe_bus();

// Full snapshot for GET /api/state and the SSE `state` event.
StateSnapshot read_state();

void lock_api();
void unlock_api();
void lock_settings();
void unlock_settings();

}  // namespace e4m::api::detail
