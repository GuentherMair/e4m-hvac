#include "e4m/api/platform_state.hpp"

#include <cstring>

namespace e4m::api {
std::string_view ota_token(OtaState s) {
  switch (s) {
    case OtaState::Idle: return "idle";
    case OtaState::Receiving: return "receiving";
    case OtaState::Verifying: return "verifying";
    case OtaState::Done: return "done";
    case OtaState::Failed: return "failed";
  }
  return "idle";
}

std::string_view log_level_token(LogLevel l) {
  switch (l) {
    case LogLevel::Error: return "error";
    case LogLevel::Warn: return "warn";
    case LogLevel::Info: return "info";
    case LogLevel::Debug: return "debug";
  }
  return "info";
}

Ip4Text format_ip4(uint32_t ip4) {
  uint8_t b[4];
  std::memcpy(b, &ip4, 4);  // network order = memory order
  Ip4Text t;
  size_t n = 0;
  for (size_t i = 0; i < 4; ++i) {
    if (i != 0) t.buf[n++] = '.';
    const unsigned v = b[i];
    if (v >= 100) t.buf[n++] = static_cast<char>('0' + v / 100);
    if (v >= 10) t.buf[n++] = static_cast<char>('0' + (v / 10) % 10);
    t.buf[n++] = static_cast<char>('0' + v % 10);
  }
  t.len = n;
  return t;
}

void write_net(json::Writer& w, const NetSnapshot& n) {
  w.begin_object();
  if (n.sta_up) {
    const Ip4Text ip = format_ip4(n.ip4);
    w.key("ip").value(ip.view());
    w.key("rssi").value(static_cast<int64_t>(n.rssi));
  }
  w.key("mqtt").value(n.mqtt);
  w.key("ap").value(n.ap);
  w.end_object();
}

void write_sys(json::Writer& w, const SysSnapshot& s) {
  w.begin_object();
  w.key("fw").value(s.fw);
  w.key("uptime_s").value(s.uptime_s);
  w.key("heap_free").value(s.heap_free);
  w.key("setup").value(s.setup);
  w.key("ota").value(ota_token(s.ota));
  if (s.epoch_s > 0) {
    w.key("time").begin_object();
    w.key("epoch").value(s.epoch_s);
    w.key("offset_min").value(static_cast<int64_t>(s.utc_offset_min));
    w.key("clock_12h").value(s.clock_12h);
    w.end_object();
  }
  w.end_object();
}

void write_log_line(json::Writer& w, const LogLine& line) {
  w.begin_object();
  w.key("n").value(line.seq);
  w.key("t").value(static_cast<uint64_t>(line.t_us / 1000));
  w.key("l").value(log_level_token(line.level));
  w.key("m").value(line.text);
  w.end_object();
}

bool publish_net(SseHub& hub, const NetSnapshot& n) {
  return publish_json(hub, "net", [&](json::Writer& w) { write_net(w, n); });
}

bool publish_ota(SseHub& hub, OtaState state, uint8_t percent) {
  return publish_json(hub, "ota", [&](json::Writer& w) {
    w.begin_object();
    w.key("state").value(ota_token(state));
    w.key("percent").value(static_cast<uint64_t>(percent));
    w.end_object();
  });
}

bool publish_log(SseHub& hub, const LogLine& line) {
  return publish_json(hub, "log",
                      [&](json::Writer& w) { write_log_line(w, line); });
}

}  // namespace e4m::api
