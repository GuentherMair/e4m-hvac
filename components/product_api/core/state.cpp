#include "e4m/product_api/state.hpp"

#include <cmath>

#include "e4m/api/platform_state.hpp"
#include "e4m/tokens.hpp"

namespace e4m::api {
namespace {

// Values that cannot be shown as a plain decimal are left out, never
// printed as NaN, inf or a placeholder.
bool shown(float v) { return std::isfinite(v) && std::fabs(v) < 1e7f; }

void put_num(json::Writer& w, std::string_view key, float v, uint8_t dec) {
  if (shown(v)) w.key(key).value(v, dec);
}

// -1 = unknown: left out.
void put_flag(json::Writer& w, std::string_view key, int8_t v) {
  if (v >= 0) w.key(key).value(v != 0);
}

void put_token(json::Writer& w, std::string_view key, std::string_view tok) {
  if (!tok.empty()) w.key(key).value(tok);
}

std::string_view kind_token(SensorKind k) {
  switch (k) {
    case SensorKind::Bme688: return "bme688";
    case SensorKind::Env4: return "env4";
    case SensorKind::None: break;
  }
  return "none";
}

}  // namespace

void write_hvac(json::Writer& w, const HvacSnapshot& h) {
  w.begin_object();
  w.key("link").value(h.link);
  w.key("stale").value(h.stale);
  if (h.have_settings) {
    const HvacSettings& s = h.settings;
    put_token(w, "power", to_token(s.power));
    put_token(w, "mode", to_token(s.mode));
    put_num(w, "setpoint", s.setpoint_c, 1);
    put_token(w, "fan", to_token(s.fan));
    put_token(w, "vane", to_token(s.vane));
    put_token(w, "wide_vane", to_token(s.wide_vane));
    w.key("isee").value(s.isee);
  }
  if (h.have_status) {
    put_num(w, "room_temp", h.status.room_temp_c, 1);
    w.key("operating").value(h.status.operating);
    w.key("compressor_hz").value(static_cast<uint64_t>(h.status.compressor_hz));
  }
  w.key("remote_active").value(h.status.remote_active);
  w.end_object();
}

void write_limits(json::Writer& w, const Limits& l, bool display_f) {
  w.begin_object();
  w.key("min").value(static_cast<uint64_t>(l.min_c));
  w.key("max").value(static_cast<uint64_t>(l.max_c));
  if (l.step == 1.0f) {
    w.key("step").value(int64_t{1});
  } else {
    put_num(w, "step", l.step, 1);
  }
  w.key("heat").value(l.heat_supported);
  w.key("extended").value(l.extended);
  w.key("display_f").value(display_f);
  w.end_object();
}

void write_env(json::Writer& w, const EnvSnapshot& e) {
  w.begin_object();
  w.key("present").value(e.present);
  if (e.present) {
    put_token(w, "kind", kind_token(e.kind));
    if (e.have_reading) {
      const EnvReading& r = e.reading;
      put_num(w, "temperature", r.t_c, 1);
      put_num(w, "humidity", r.rh_pct, 1);
      put_num(w, "pressure", r.p_pa / 100.0f, 1);
      put_num(w, "dew_point", r.dew_point_c, 1);
      put_num(w, "abs_humidity", r.abs_humidity_gm3, 1);
      put_num(w, "gas_kohm", r.gas_ohm / 1000.0f, 1);
      if (shown(r.iaq)) {
        w.key("iaq").value(static_cast<int64_t>(std::lround(r.iaq)));
      }
      if (r.iaq_accuracy != 0xFF) {
        w.key("iaq_accuracy").value(static_cast<uint64_t>(r.iaq_accuracy));
      }
      put_flag(w, "ventilate", r.ventilate);
      put_flag(w, "humidify", r.humidify);
      put_num(w, "outdoor", r.outdoor_c, 1);
      if (r.rh_gate != RhGate::Unknown) {
        put_token(w, "vent_rh", to_token(r.rh_gate));
      }
    }
    w.key("valid").begin_object();
    w.key("climate").value(e.have_reading && e.reading.valid_climate);
    if (e.has_iaq) w.key("iaq").value(e.have_reading && e.reading.valid_iaq);
    w.end_object();
  }
  w.end_object();
}

void write_product_state(json::Writer& w, const ProductState& s) {
  w.key("hvac");
  write_hvac(w, s.hvac);
  w.key("limits");
  write_limits(w, s.limits, s.display_f);
  w.key("env");
  write_env(w, s.env);
}

bool publish_hvac(SseHub& hub, const HvacSnapshot& h) {
  return publish_json(hub, "hvac", [&](json::Writer& w) { write_hvac(w, h); });
}

bool publish_env(SseHub& hub, const EnvSnapshot& e) {
  return publish_json(hub, "env", [&](json::Writer& w) { write_env(w, e); });
}

}  // namespace e4m::api
