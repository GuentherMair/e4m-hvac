#pragma once

#include "e4m/api/sse.hpp"
#include "e4m/json/json.hpp"
#include "e4m/product_api/ports.hpp"

// JSON of the HVAC and environment sections and the SSE events
// that carry them.
namespace e4m::api {

void write_hvac(json::Writer& w, const HvacSnapshot& h);
void write_limits(json::Writer& w, const Limits& l, bool display_f);
void write_env(json::Writer& w, const EnvSnapshot& e);

// The members `hvac`, `limits` and `env` of the state document.
void write_product_state(json::Writer& w, const ProductState& s);

bool publish_hvac(SseHub& hub, const HvacSnapshot& h);
bool publish_env(SseHub& hub, const EnvSnapshot& e);

}  // namespace e4m::api
