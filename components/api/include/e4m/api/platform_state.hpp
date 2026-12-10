#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "e4m/api/ports.hpp"
#include "e4m/api/sse.hpp"
#include "e4m/json/json.hpp"
#include "e4m/types.hpp"

// PLATFORM: snapshot sections every firmware has (net, sys) and the SSE
// events that carry no product knowledge.
namespace e4m::api {

struct NetSnapshot {
  bool sta_up = false;
  uint32_t ip4 = 0;  // network byte order, as in the StaUp event
  int8_t rssi = 0;
  bool mqtt = false;
  bool ap = false;
};

struct SysSnapshot {
  std::string_view fw;  // static text
  uint64_t uptime_s = 0;
  uint32_t heap_free = 0;
  bool setup = false;
  OtaState ota = OtaState::Idle;
  // Wall clock; 0 until the time is set. The offset includes daylight
  // saving, so epoch + offset is the local time.
  int64_t epoch_s = 0;
  int16_t utc_offset_min = 0;
  bool clock_12h = false;  // net.clock_12h: how the web UI shows the time
};

std::string_view ota_token(OtaState s);
std::string_view log_level_token(LogLevel l);

// "a.b.c.d" from the in-memory (network order) bytes of ip4.
struct Ip4Text {
  std::array<char, 16> buf{};
  size_t len = 0;
  std::string_view view() const { return {buf.data(), len}; }
};
Ip4Text format_ip4(uint32_t ip4_network_order);

// Whole JSON objects; `ip` and `rssi` only while the station is up.
void write_net(json::Writer& w, const NetSnapshot& n);
void write_sys(json::Writer& w, const SysSnapshot& s);
// {"n":seq,"t":uptime_ms,"l":"info","m":"text"}
void write_log_line(json::Writer& w, const LogLine& line);

// Formats one event into a stack buffer and queues it; false when the
// document or the frame does not fit.
template <class WriteFn>
bool publish_json(SseHub& hub, std::string_view event, WriteFn write) {
  char buf[kSseMessageMax];
  json::Writer w(buf, sizeof buf);
  write(w);
  if (!w.complete()) return false;
  return hub.publish(event, w.view());
}

// Each formats one event and queues it for every SSE client; false when it
// could not be framed.
bool publish_net(SseHub& hub, const NetSnapshot& n);
bool publish_ota(SseHub& hub, OtaState state, uint8_t percent);
bool publish_log(SseHub& hub, const LogLine& line);

}  // namespace e4m::api
