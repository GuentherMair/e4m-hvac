#pragma once

#include <unity.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "e4m/product_events.hpp"
#include "fake_clock.hpp"
#include "mqtt_fake_transport.hpp"

namespace e4m::mqtt_test {

constexpr uint64_t kSec = 1000000u;

inline const char* kHost = "hvac-a1b2c3";
inline const char* kBase = "e4m/hvac-a1b2c3";

// A bridge with fakes and a config for the full BSEC build.
struct Rig {
  fakes::MqttFakeTransport tx;
  fakes::MqttFakeSink sink;
  fakes::MqttFakeSysInfo sys;
  fakes::FakeClock clock;
  mqtt_bridge::MqttConfig cfg;
  mqtt_bridge::Bridge b{tx, sink, sink, sys};

  Rig() {
    cfg.hostname = kHost;
    cfg.node_id = "a1b2c3";
    cfg.fw_version = "1.0.0";
    cfg.sensor_kind = SensorKind::Bme688;
    cfg.bsec2 = true;
    b.configure(cfg);
  }

  uint64_t now() const { return clock.now_us(); }
  void advance(uint64_t us) { clock.advance_us(us); }
  void advance_s(uint64_t s) { clock.advance_us(s * kSec); }

  void tick() { b.tick(now()); }
  // Ticks until the bridge has nothing due right now.
  int settle(int guard = 200) {
    int n = 0;
    do {
      b.tick(now());
      ++n;
    } while (b.next_due_us() <= now() && n < guard);
    return n;
  }
  // Connect and run the whole connect sequence; clears the recorder.
  void connect(bool keep_log = false) {
    b.on_link(true);
    settle();
    if (!keep_log) tx.clear();
  }

  std::string topic(const char* suffix) const {
    return std::string(kBase) + "/" + suffix;
  }
  const fakes::MqttMsg* last(const char* suffix) const {
    return tx.last(topic(suffix));
  }
  size_t count(const char* suffix) const { return tx.count(topic(suffix)); }

  void msg(const char* suffix, std::string_view payload,
           bool retained = false) {
    b.on_message(topic(suffix), payload, retained);
  }
};

using Doc = json::BasicDocument<256>;
constexpr json::ParseLimits kLimits{256, 6, 4096};

inline bool parse_into(Doc& d, std::string_view s) {
  return d.parse(s, kLimits).ok();
}

inline HvacSettings cool_settings() {
  HvacSettings s;
  s.power = Power::On;
  s.mode = Mode::Cool;
  s.setpoint_c = 22.0f;
  s.fan = Fan::Auto;
  s.vane = Vane::Auto;
  s.wide_vane = WideVane::C;
  return s;
}

inline HvacStatus status(float room, bool operating, uint8_t hz,
                         bool remote = false) {
  HvacStatus st;
  st.room_temp_c = room;
  st.operating = operating;
  st.compressor_hz = hz;
  st.remote_active = remote;
  return st;
}

inline EnvReading reading(float t, float rh, float p_pa, uint64_t at_us) {
  EnvReading r;
  r.t_c = t;
  r.rh_pct = rh;
  r.p_pa = p_pa;
  r.dew_point_c = 9.0f;
  r.abs_humidity_gm3 = 8.0f;
  r.valid_climate = true;
  r.at_us = at_us;
  return r;
}

}  // namespace e4m::mqtt_test
