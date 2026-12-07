#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

#include "e4m/api/product_ports.hpp"
#include "e4m/api/sse.hpp"
#include "e4m/json/json.hpp"

// PRODUCT: JSON of the HVAC and environment sections and the SSE events
// that carry them.
namespace e4m::api {

void write_hvac(json::Writer& w, const HvacSnapshot& h);
void write_limits(json::Writer& w, const Limits& l, bool display_f);
void write_env(json::Writer& w, const EnvSnapshot& e);

// The whole GET /api/state document (docs/spec/rest-api.md).
void write_state(json::Writer& w, const StateSnapshot& s);
std::optional<std::string_view> state_json(const StateSnapshot& s, char* buf,
                                           size_t cap);

std::string_view cmd_reason_token(CmdReason r);

// {"id":n,"ok":bool[,"error":"<reason>"]}
void write_cmd(json::Writer& w, uint32_t id, CmdResult result,
               CmdReason reason);

bool publish_state(SseHub& hub, const StateSnapshot& s);
bool publish_hvac(SseHub& hub, const HvacSnapshot& h);
bool publish_env(SseHub& hub, const EnvSnapshot& e);
bool publish_cmd(SseHub& hub, uint32_t id, CmdResult result, CmdReason reason);

// New stream: registers the client (evicting the oldest when full) and
// queues the full `state` for it. `evicted` must be closed by the glue.
SseOpen open_stream(SseHub& hub, const StateSnapshot& s);

}  // namespace e4m::api
