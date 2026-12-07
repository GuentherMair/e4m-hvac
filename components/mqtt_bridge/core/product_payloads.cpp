#include "e4m/mqtt_bridge/product_payloads.hpp"

#include <cmath>
#include <cstring>

#include "e4m/sensors/derived.hpp"
#include "e4m/tokens.hpp"

namespace e4m::mqtt_bridge {
namespace {

using json::Writer;

void put_float(Writer& w, std::string_view key, float v, uint8_t decimals) {
  if (!std::isfinite(v)) return;
  w.key(key).value(v, decimals);
}

// -1 = unknown: left out.
void put_flag(Writer& w, std::string_view key, int8_t v) {
  if (v >= 0) w.key(key).value(v != 0);
}

// Index values are whole numbers; a value outside +-1e6 is noise.
void put_whole(Writer& w, std::string_view key, float v) {
  if (!std::isfinite(v) || std::fabs(v) > 1.0e6f) return;
  w.key(key).value(static_cast<int64_t>(std::lround(v)));
}

}  // namespace

bool write_hvac_state(Writer& w, const HvacStateView& v) {
  w.begin_object().key("link").value(v.link);
  const bool have_data = v.settings != nullptr || v.status != nullptr;
  if (const HvacSettings* s = v.settings) {
    w.key("power").value(to_token(s->power));
    w.key("mode").value(to_token(s->mode));
    put_float(w, "setpoint", s->setpoint_c, 1);
    w.key("fan").value(to_token(s->fan));
    w.key("vane").value(to_token(s->vane));
    w.key("wide_vane").value(to_token(s->wide_vane));
    w.key("isee").value(s->isee);
  }
  if (const HvacStatus* st = v.status) {
    put_float(w, "room_temp", st->room_temp_c, 1);
    w.key("operating").value(st->operating);
    w.key("compressor_hz").value(static_cast<uint64_t>(st->compressor_hz));
    w.key("remote_active").value(st->remote_active);
  }
  if (!v.link && have_data) w.key("stale").value(true);
  w.end_object();
  return w.complete();
}

bool write_env_state(Writer& w, const EnvDocInput& in) {
  if (in.reading == nullptr) return false;
  const EnvReading& r = *in.reading;
  w.begin_object();
  w.key("schema").value(static_cast<uint64_t>(kEnvSchema));
  w.key("seq").value(static_cast<uint64_t>(in.seq));
  if (in.ts && *in.ts >= 0) w.key("ts").value(*in.ts);
  w.key("uptime_s").value(r.at_us / 1000000ull);

  if (r.valid_climate) {
    put_float(w, "temperature", r.t_c, 1);
    put_float(w, "humidity", r.rh_pct, 1);
    if (std::isfinite(r.p_pa)) {
      put_float(w, "pressure", r.p_pa / 100.0f, 1);
      if (in.altitude_m) {
        const float sl = sensors::sea_level_pressure_pa(r.p_pa, *in.altitude_m);
        put_float(w, "pressure_sl", sl / 100.0f, 1);
      }
    }
    float dew = r.dew_point_c;
    if (!std::isfinite(dew)) dew = sensors::dew_point_c(r.t_c, r.rh_pct);
    put_float(w, "dew_point", dew, 1);
    float ah = r.abs_humidity_gm3;
    if (!std::isfinite(ah)) ah = sensors::abs_humidity_gm3(r.t_c, r.rh_pct);
    put_float(w, "abs_humidity", ah, 1);
  }
  put_float(w, "gas_kohm", r.gas_ohm / 1000.0f, 1);
  if (r.valid_iaq) {
    put_whole(w, "iaq", r.iaq);
    put_whole(w, "static_iaq", r.static_iaq);
  }
  if (r.iaq_accuracy != 0xFF) {
    w.key("iaq_accuracy").value(static_cast<uint64_t>(r.iaq_accuracy));
  }
  if (r.valid_iaq) {
    put_whole(w, "co2eq", r.co2eq_ppm);
    put_float(w, "bvoc", r.bvoc_ppm, 2);
    put_whole(w, "gas_pct", r.gas_pct);
  }
  put_flag(w, "ventilate", r.ventilate);
  put_flag(w, "humidify", r.humidify);
  w.key("valid").begin_object();
  w.key("climate").value(r.valid_climate);
  if (in.has_iaq) w.key("iaq").value(r.valid_iaq);
  w.end_object();
  w.end_object();
  return w.complete();
}

bool write_env_loss(Writer& w, uint32_t seq, bool has_iaq) {
  w.begin_object();
  w.key("schema").value(static_cast<uint64_t>(kEnvSchema));
  w.key("seq").value(static_cast<uint64_t>(seq));
  w.key("valid").begin_object();
  w.key("climate").value(false);
  if (has_iaq) w.key("iaq").value(false);
  w.end_object();
  w.end_object();
  return w.complete();
}

size_t format_ip4(uint32_t ip4, char (&out)[16]) {
  uint8_t b[4];
  std::memcpy(b, &ip4, sizeof b);
  size_t n = 0;
  for (int i = 0; i < 4; ++i) {
    if (i > 0) out[n++] = '.';
    const unsigned v = b[i];
    if (v >= 100) out[n++] = static_cast<char>('0' + v / 100);
    if (v >= 10) out[n++] = static_cast<char>('0' + (v / 10) % 10);
    out[n++] = static_cast<char>('0' + v % 10);
  }
  out[n] = '\0';
  return n;
}

bool write_sys_state(Writer& w, const SysStateView& v) {
  w.begin_object();
  if (!v.fw.empty()) w.key("fw").value(v.fw);
  if (v.ip4) {
    char ip[16];
    const size_t n = format_ip4(*v.ip4, ip);
    w.key("ip").value(std::string_view(ip, n));
  }
  if (v.rssi) w.key("rssi").value(static_cast<int64_t>(*v.rssi));
  w.key("uptime_s").value(v.uptime_s);
  w.key("heap_free").value(static_cast<uint64_t>(v.heap_free));
  if (!v.reset.empty()) w.key("reset").value(v.reset);
  w.end_object();
  return w.complete();
}

std::string_view error_token(CmdReason r) {
  switch (r) {
    case CmdReason::Range: return "range";
    case CmdReason::Unsupported: return "unsupported";
    case CmdReason::Invalid: return "invalid";
    case CmdReason::Link: return "link";
    case CmdReason::Timeout: return "timeout";
    case CmdReason::Mismatch: return "mismatch";
    case CmdReason::Busy: return "busy";
    case CmdReason::None: break;
  }
  return "invalid";
}

bool write_result(Writer& w, const ResultView& v) {
  w.begin_object().key("id").value(static_cast<uint64_t>(v.id));
  w.key("ok").value(v.ok);
  if (!v.ok) w.key("error").value(v.error);
  w.end_object();
  return w.complete();
}

bool write_packet(Writer& w, const HvacPacket& p) {
  static constexpr char kHex[] = "0123456789abcdef";
  char hex[32 * 3];
  const size_t len = p.len < sizeof p.data ? p.len : sizeof p.data;
  size_t n = 0;
  for (size_t i = 0; i < len; ++i) {
    if (i > 0) hex[n++] = ' ';
    hex[n++] = kHex[p.data[i] >> 4];
    hex[n++] = kHex[p.data[i] & 0x0F];
  }
  w.begin_object();
  w.key("dir").value(p.dir == PacketDir::Tx ? "tx" : "rx");
  w.key("hex").value(std::string_view(hex, n));
  w.key("t").value(p.t_us / 1000ull);
  w.end_object();
  return w.complete();
}

}  // namespace e4m::mqtt_bridge
