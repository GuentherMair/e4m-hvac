#include "e4m/api/product_routes.hpp"

#include <array>
#include <cmath>

#include "e4m/api/config_engine.hpp"
#include "e4m/api/product_state.hpp"
#include "e4m/tokens.hpp"
#include "e4m/types.hpp"
#include "e4m/units/convert.hpp"

namespace e4m::api {
namespace {

ProductCtx& ctx(const HandlerArgs& a) {
  return *static_cast<ProductCtx*>(a.ctx);
}

// --- unit and env groups ----------------------------------------------------

struct UnitConfig {
  using Codec = settings::UnitCodec;

  static bool parse(const json::Value& o, Scratch&, Codec::Patch& p,
                    Fail& f) {
    return read_opt_bool(o, "display_f", p.display_f, f) &&
           read_opt_int32(o, "min_c", p.min_c, f) &&
           read_opt_int32(o, "max_c", p.max_c, f) &&
           read_opt_float(o, "step", p.step, f) &&
           read_opt_bool(o, "heat_supported", p.heat_supported, f) &&
           read_opt_bool(o, "led_enabled", p.led_enabled, f) &&
           read_opt_int32(o, "remote_temp_timeout_s", p.remote_temp_timeout_s,
                          f);
  }

  static void write(json::Writer& w, const settings::UnitPublic& v) {
    w.begin_object();
    w.key("display_f").value(v.display_f);
    w.key("min_c").value(static_cast<uint64_t>(v.min_c));
    w.key("max_c").value(static_cast<uint64_t>(v.max_c));
    w.key("step").value(v.step == settings::Step::Half ? 0.5f : 1.0f, 1);
    w.key("heat_supported").value(v.heat_supported);
    w.key("led_enabled").value(v.led_enabled);
    w.key("remote_temp_timeout_s")
        .value(static_cast<uint64_t>(v.remote_temp_timeout_s));
    w.end_object();
  }
};

struct EnvConfig {
  using Codec = settings::EnvCodec;

  static bool parse(const json::Value& o, Scratch& s, Codec::Patch& p,
                    Fail& f) {
    return read_opt_float(o, "temp_offset_c", p.temp_offset_c, f) &&
           read_opt_int32(o, "altitude_m", p.altitude_m, f) &&
           read_opt_int32(o, "vent_iaq_on", p.vent_iaq_on, f) &&
           read_opt_int32(o, "vent_iaq_off", p.vent_iaq_off, f) &&
           read_opt_int32(o, "vent_rh_on", p.vent_rh_on, f) &&
           read_opt_int32(o, "vent_rh_off", p.vent_rh_off, f) &&
           read_opt_int32(o, "humid_rh_on", p.humid_rh_on, f) &&
           read_opt_int32(o, "humid_rh_off", p.humid_rh_off, f) &&
           read_opt_int32(o, "demand_dwell_s", p.demand_dwell_s, f) &&
           read_opt_token(o, "out_src", s, parse_outdoor_source, p.out_src,
                          f) &&
           read_opt_string(o, "out_topic", s, p.out_topic, f) &&
           read_opt_long_string(o, "out_url", s, p.out_url, f) &&
           read_opt_string(o, "out_path", s, p.out_path, f) &&
           read_opt_int32(o, "out_poll_min", p.out_poll_min, f) &&
           read_opt_int32(o, "out_max_age_min", p.out_max_age_min, f) &&
           read_opt_int32(o, "wall_factor_pct", p.wall_factor_pct, f) &&
           read_opt_bool(o, "season_on", p.season_on, f) &&
           read_opt_int32(o, "winter_from", p.winter_from, f) &&
           read_opt_int32(o, "winter_to", p.winter_to, f);
  }

  static void write(json::Writer& w, const settings::EnvPublic& v) {
    w.begin_object();
    w.key("temp_offset_c").value(v.temp_offset_c, 1);
    w.key("altitude_m").value(static_cast<int64_t>(v.altitude_m));
    const auto num = [&w](std::string_view key, uint16_t value) {
      w.key(key).value(static_cast<uint64_t>(value));
    };
    num("vent_iaq_on", v.vent_iaq_on);
    num("vent_iaq_off", v.vent_iaq_off);
    num("vent_rh_on", v.vent_rh_on);
    num("vent_rh_off", v.vent_rh_off);
    num("humid_rh_on", v.humid_rh_on);
    num("humid_rh_off", v.humid_rh_off);
    num("demand_dwell_s", v.demand_dwell_s);
    w.key("out_src").value(to_token(v.out_src));
    w.key("out_topic").value(v.out_topic.view());
    w.key("out_url").value(v.out_url.view());
    w.key("out_path").value(v.out_path.view());
    num("out_poll_min", v.out_poll_min);
    num("out_max_age_min", v.out_max_age_min);
    num("wall_factor_pct", v.wall_factor_pct);
    w.key("season_on").value(v.season_on);
    num("winter_from", v.winter_from);
    num("winter_to", v.winter_to);
    w.end_object();
  }
};

void unit_get(const HandlerArgs& a, Response& r) {
  config_get<UnitConfig>(*ctx(a).settings, r);
}
void unit_put(const HandlerArgs& a, Response& r) {
  config_put<UnitConfig>(*ctx(a).settings, a.req, r);
}
void env_get(const HandlerArgs& a, Response& r) {
  config_get<EnvConfig>(*ctx(a).settings, r);
}
void env_put(const HandlerArgs& a, Response& r) {
  config_put<EnvConfig>(*ctx(a).settings, a.req, r);
}

// --- state ------------------------------------------------------------------

void state_get(const HandlerArgs& a, Response& r) {
  const StateSnapshot snap = ctx(a).state->snapshot();
  auto w = r.json_writer();
  write_state(w, snap);
  respond_json(r, 200, w);
}

// --- hvac -------------------------------------------------------------------

// Reads one enumerated token (case-insensitive, escapes decoded).
template <class E, class ParseFn>
bool read_token(const json::Value& o, const char* key, ParseFn parse,
                std::optional<E>& out, Response& r) {
  char buf[16];
  std::string_view s;
  const Get g = get_string(o, key, buf, sizeof buf, s);
  if (g == Get::Absent) return true;
  if (g == Get::Ok) {
    if (const auto v = parse(s)) {
      out = *v;
      return true;
    }
  }
  respond_error(r, Err::Invalid, key);
  return false;
}

bool read_patch(const json::Value& o, const Limits& limits, SettingsPatch& p,
                Response& r) {
  if (!read_token<Power>(o, "power", parse_power, p.power, r)) return false;
  if (!read_token<Mode>(o, "mode", parse_mode, p.mode, r)) return false;
  if (!read_token<Fan>(o, "fan", parse_fan, p.fan, r)) return false;
  if (!read_token<Vane>(o, "vane", parse_vane, p.vane, r)) return false;
  if (!read_token<WideVane>(o, "wide_vane", parse_wide_vane, p.wide_vane, r)) {
    return false;
  }
  if (p.mode && *p.mode == Mode::Heat && !limits.heat_supported) {
    respond_error(r, Err::Invalid, "mode");
    return false;
  }
  float sp = 0;
  const Get g = get_float(o, "setpoint", sp);
  if (g == Get::Ok) {
    const bool inside =
        sp >= static_cast<float>(limits.min_c) &&
        sp <= static_cast<float>(limits.max_c);
    if (!inside || !units::is_on_grid(sp, limits.step)) {
      respond_error(r, Err::Range, "setpoint");
      return false;
    }
    p.setpoint_c = sp;
  } else if (g != Get::Absent) {
    respond_error(r, err_of(g), "setpoint");
    return false;
  }
  return true;
}

void post_result(Response& r, Post p) {
  switch (p) {
    case Post::Ok: break;
    case Post::Busy: respond_error(r, Err::Busy); return;
    case Post::NotReady: respond_error(r, Err::NotReady); return;
  }
}

void hvac_post(const HandlerArgs& a, Response& r) {
  json::Document doc;
  if (!parse_json_object(a.req, doc, r)) return;
  ProductCtx& c = ctx(a);
  SettingsPatch patch;
  if (!read_patch(doc.root(), c.state->snapshot().limits, patch, r)) return;
  if (patch.empty()) {
    respond_error(r, Err::Invalid);
    return;
  }
  HvacSetCmd cmd{};
  cmd.cmd_id = c.commands->next_cmd_id();
  cmd.origin = CmdOrigin::Rest;
  cmd.patch = patch;
  const Post p = c.commands->post(cmd);
  if (p != Post::Ok) {
    post_result(r, p);
    return;
  }
  auto w = r.json_writer();
  w.begin_object().key("id").value(cmd.cmd_id).end_object();
  respond_json(r, 202, w);
}

void remote_temp_post(const HandlerArgs& a, Response& r) {
  json::Document doc;
  if (!parse_json_object(a.req, doc, r)) return;
  const json::Value t = doc.root().get("temp");
  RemoteTempCmd cmd{};
  cmd.origin = CmdOrigin::Rest;
  if (t.is_null()) {
    cmd.clear = true;
  } else {
    float v = 0;
    const Get g = get_float(doc.root(), "temp", v);
    if (g != Get::Ok) {
      respond_error(r, err_of(g), "temp");
      return;
    }
    if (v < kRemoteTempMinC || v > kRemoteTempMaxC) {
      respond_error(r, Err::Range, "temp");
      return;
    }
    cmd.value_c = v;
  }
  const Post p = ctx(a).commands->post(cmd);
  if (p != Post::Ok) {
    post_result(r, p);
    return;
  }
  respond_empty(r, 204);
}

constexpr Route kRoutes[] = {
    {Method::Get, "/api/state", AuthClass::Session, RouteKind::Handler,
     BodyMode::None, &state_get},
    {Method::Post, "/api/hvac", AuthClass::Session, RouteKind::Handler,
     BodyMode::Json, &hvac_post},
    {Method::Post, "/api/hvac/remote_temp", AuthClass::Session,
     RouteKind::Handler, BodyMode::Json, &remote_temp_post},
    {Method::Get, "/api/config/unit", AuthClass::Session, RouteKind::Handler,
     BodyMode::None, &unit_get},
    {Method::Put, "/api/config/unit", AuthClass::Session, RouteKind::Handler,
     BodyMode::Json, &unit_put},
    {Method::Get, "/api/config/env", AuthClass::Session, RouteKind::Handler,
     BodyMode::None, &env_get},
    {Method::Put, "/api/config/env", AuthClass::Session, RouteKind::Handler,
     BodyMode::Json, &env_put},
};

}  // namespace

RouteGroup product_routes(ProductCtx& c) {
  return RouteGroup{kRoutes, sizeof kRoutes / sizeof kRoutes[0], &c};
}

}  // namespace e4m::api
