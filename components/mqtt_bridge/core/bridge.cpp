#include "e4m/mqtt_bridge/bridge.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "e4m/mqtt_bridge/product_commands.hpp"
#include "e4m/mqtt_bridge/product_payloads.hpp"
#include "e4m/outdoor/temperature.hpp"
#include "e4m/tokens.hpp"

namespace e4m::mqtt_bridge {
namespace {

constexpr uint64_t kMicro = 1000000ull;

// A topic to subscribe to: no wildcards or `$`, no control characters, no
// empty level, and never one of ours (that would feed our output back in).
bool outdoor_topic_ok(std::string_view s, std::string_view base) {
  if (s.empty() || s.size() > kMaxOutdoorTopic) return false;
  if (s.front() == '$' || s.back() == '/') return false;
  bool after_slash = false;
  for (char c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7F || c == '+' || c == '#') return false;
    if (c == '/' && after_slash) return false;
    after_slash = c == '/';
  }
  return !(s.substr(0, base.size()) == base &&
           (s.size() == base.size() || s[base.size()] == '/'));
}

bool same_f(float a, float b) {
  return (std::isnan(a) && std::isnan(b)) || a == b;
}

bool same_settings(const HvacSettings& a, const HvacSettings& b) {
  return a.power == b.power && a.mode == b.mode &&
         same_f(a.setpoint_c, b.setpoint_c) && a.fan == b.fan &&
         a.vane == b.vane && a.wide_vane == b.wide_vane && a.isee == b.isee;
}

bool same_features(const EntityFeatures& a, const EntityFeatures& b) {
  return a.heat_supported == b.heat_supported &&
         a.min_c == b.min_c && a.max_c == b.max_c && a.step == b.step &&
         a.sensor_kind == b.sensor_kind && a.bsec2 == b.bsec2 &&
         a.altitude_set == b.altitude_set;
}

int64_t floor_div(int64_t a, int64_t b) {
  int64_t q = a / b;
  if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
  return q;
}

// Moved by at least thr; a value that appeared or vanished always counts.
bool moved(float now_v, float then_v, double thr) {
  const bool a = std::isfinite(now_v);
  const bool b = std::isfinite(then_v);
  if (a != b) return true;
  return a && std::fabs(static_cast<double>(now_v) - then_v) >= thr;
}

}  // namespace

// ---- configuration ---------------------------------------------------------

ConfigStatus Bridge::configure(const MqttConfig& cfg) {
  Topics t;
  ConfigStatus status =
      check(cfg, t.build(cfg.base_topic_template, cfg.hostname));
  if (fatal(status)) return status;

  const EntityFeatures old_features = features_;
  const FixedText<kMaxOutdoorTopic> old_out = out_topic_;
  topics_ = t;
  features_.heat_supported = cfg.heat_supported;
  features_.min_c = std::min(cfg.min_c, cfg.max_c);
  features_.max_c = std::max(cfg.min_c, cfg.max_c);
  features_.step = cfg.step == 0.5f ? 0.5f : 1.0f;
  features_.sensor_kind =
      observed_kind_ != SensorKind::None ? observed_kind_ : cfg.sensor_kind;
  features_.bsec2 = cfg.bsec2;
  features_.altitude_set = cfg.altitude_m.has_value();
  altitude_m_ = cfg.altitude_m;
  env_interval_.set_period(
      std::clamp<uint16_t>(cfg.env_interval_s, kEnvIntervalMinS,
                           kEnvIntervalMaxS) *
      kMicro);
  configure_outdoor(cfg, t.base.view(), status);
  // Only a topic to listen to needs the broker to be told again.
  const bool moved =
      !out_topic_.empty() && old_out.view() != out_topic_.view();
  commit(cfg, t, moved, !same_features(old_features, features_));
  features_.discovery = discovery_on();
  return status;
}

void Bridge::configure_outdoor(const MqttConfig& cfg, std::string_view base,
                               ConfigStatus& status) {
  out_topic_.clear();
  out_path_.clear();
  out_fahrenheit_ = cfg.out_fahrenheit;
  if (cfg.out_topic.empty()) return;
  if (!outdoor_topic_ok(cfg.out_topic, base)) {
    if (status == ConfigStatus::Ok) status = ConfigStatus::BadForeignTopic;
    return;
  }
  if (!out_path_.assign(cfg.out_path)) {
    if (status == ConfigStatus::Ok) status = ConfigStatus::BadForeignPath;
    return;
  }
  out_topic_.assign(cfg.out_topic);
}

// ---- inbound ---------------------------------------------------------------

size_t Bridge::commands(Sub* out) const {
  out[0] = Sub{topics_.hvac_set.view(), 1};
  out[1] = Sub{topics_.hvac_remote_temp.view(), 1};
  return 2;
}

void Bridge::on_command(size_t index, std::string_view payload) {
  if (index == 0) {
    handle_hvac_set(payload);
  } else {
    handle_remote_temp(payload);
  }
}

std::string_view Bridge::result_topic() const {
  return topics_.hvac_result.view();
}

size_t Bridge::foreign(Sub* out) const {
  if (out_topic_.empty()) return 0;
  out[0] = Sub{out_topic_.view(), 1};
  return 1;
}

void Bridge::handle_hvac_set(std::string_view payload) {
  const HvacSetParse p = parse_hvac_set(payload);
  if (p.error != CmdParseError::None) {
    ++stats_.hvac_set_rejected;
    const bool json = p.error == CmdParseError::Json;
    reject_command(json ? "json" : "invalid");
    log_line(json ? "hvac/set rejected: json" : "hvac/set rejected: invalid");
    return;
  }
  ++stats_.hvac_set_accepted;
  sink_.submit_hvac(HvacSetCmd{accept_command(), CmdOrigin::Mqtt, p.patch});
}

void Bridge::handle_remote_temp(std::string_view payload) {
  const RemoteTempParse p = parse_remote_temp(payload);
  if (p.error != CmdParseError::None) {
    ++stats_.remote_temp_rejected;
    // `range` is answered as REST does; other rejects are only counted.
    if (p.error == CmdParseError::Range) {
      reject_command("range");
    }
    log_line("hvac/remote_temp rejected");
    return;
  }
  ++stats_.remote_temp_accepted;
  sink_.submit_remote_temp(RemoteTempCmd{CmdOrigin::Mqtt, p.clear, p.value_c});
}

// An outdoor temperature. A retained one may be hours old: ignored.
void Bridge::on_foreign(size_t, std::string_view payload, bool retained) {
  if (retained) {
    ++stats_.retained_ignored;
    return;
  }
  if (payload.size() > kMaxCommandBytes) {
    ++stats_.oversize_dropped;
    return;
  }
  const outdoor::Parse p = outdoor::parse_temperature(
      payload, out_path_.view(), out_fahrenheit_);
  if (p.error != outdoor::ParseError::None) {
    ++stats_.outdoor_rejected;
    char line[48];
    std::snprintf(line, sizeof line, "outdoor rejected: %s",
                  outdoor::error_text(p.error));
    log_line(line);
    return;
  }
  ++stats_.outdoor_accepted;
  sink_.submit_outdoor_temp(OutdoorTempCmd{OutdoorSource::Mqtt, p.value_c});
}

void Bridge::on_hvac_result(const HvacCmdResult& r) {
  const std::string_view why = to_token(r.reason);
  finish_command(r.cmd_id, r.result == CmdResult::Applied,
                 why.empty() ? std::string_view("invalid") : why);
}

// ---- lifecycle -------------------------------------------------------------

void Bridge::reset_product() {
  env_avail_pub_ = EnvAvail::Unknown;
  have_env_pub_ = false;
  loss_pending_ = false;
  reading_new_ = false;
  state_immediate_ = false;
  state_slow_ = false;
  coalesce_.reset();
  heartbeat_.reset();
  env_gap_.reset();
  env_interval_.reset();
}

void Bridge::begin_product() {
  state_immediate_ = true;
  if (have_reading_ && sensor_present_) {
    reading_new_ = true;
    have_env_pub_ = false;
  } else if (sensor_known_ && !sensor_present_) {
    loss_pending_ = true;
  }
}

bool Bridge::send_product(uint64_t now) {
  if (hvac_state_due(now) && !send_hvac_state(now)) return false;
  return send_env(now);
}

uint64_t Bridge::product_due_us() const {
  if (loss_pending_ || state_immediate_ ||
      env_avail_pub_ != env_avail_wanted()) {
    return 0;
  }
  uint64_t t = heartbeat_.ready_at();
  if (state_slow_) t = std::min(t, coalesce_.ready_at());
  if (reading_new_ && sensor_present_) t = std::min(t, env_due_us());
  return t;
}

// ---- hvac state ------------------------------------------------------------

void Bridge::on_hvac_link(bool connected) {
  if (hvac_link_ == connected) return;
  hvac_link_ = connected;
  state_immediate_ = true;
}

void Bridge::on_hvac_settings(const HvacSettings& s) {
  if (!have_settings_ || !same_settings(settings_, s)) state_immediate_ = true;
  settings_ = s;
  have_settings_ = true;
}

void Bridge::on_hvac_status(const HvacStatus& s) {
  if (!have_status_) {
    state_immediate_ = true;
  } else {
    if (s.operating != status_.operating ||
        s.remote_active != status_.remote_active) {
      state_immediate_ = true;
    }
    if (!same_f(s.room_temp_c, status_.room_temp_c) ||
        s.compressor_hz != status_.compressor_hz) {
      state_slow_ = true;
    }
  }
  status_ = s;
  have_status_ = true;
}

bool Bridge::hvac_state_due(uint64_t now) const {
  return state_immediate_ || (state_slow_ && coalesce_.ready(now)) ||
         heartbeat_.ready(now);
}

bool Bridge::send_hvac_state(uint64_t now) {
  const HvacStateView v{hvac_link_, have_settings_ ? &settings_ : nullptr,
                        have_status_ ? &status_ : nullptr};
  if (!send_doc(topics_.hvac_state, now, [&](json::Writer& w) {
        return write_hvac_state(w, v);
      })) {
    return false;
  }
  state_immediate_ = false;
  state_slow_ = false;
  coalesce_.mark(now);
  heartbeat_.mark(now);
  return true;
}

void Bridge::on_hvac_packet(const HvacPacket& p) {
  trace([&](json::Writer& w) { return write_packet(w, p); });
}

// ---- environment -----------------------------------------------------------

void Bridge::on_sensor_present(const SensorPresent& p) {
  const bool was_known = sensor_known_;
  const bool was_present = sensor_present_;
  sensor_known_ = true;
  if (p.present) {
    sensor_present_ = true;
    loss_pending_ = false;
    if (p.kind != SensorKind::None) observed_kind_ = p.kind;
    if (observed_kind_ != SensorKind::None &&
        observed_kind_ != features_.sensor_kind) {
      features_.sensor_kind = observed_kind_;
      restart_discovery();
    }
    return;
  }
  sensor_present_ = false;
  have_reading_ = false;
  reading_new_ = false;
  if (was_present || !was_known) loss_pending_ = true;
}

void Bridge::on_sensor_reading(const EnvReading& r) {
  if (sensor_known_ && !sensor_present_) return;
  sensor_known_ = true;
  sensor_present_ = true;
  reading_ = r;
  have_reading_ = true;
  reading_new_ = true;
}

void Bridge::on_time_synced(int64_t epoch_s, uint64_t at_us) {
  epoch_anchor_s_ = epoch_s;
  epoch_anchor_us_ = at_us;
}

bool Bridge::env_significant() const {
  if (!have_env_pub_) return true;
  const EnvReading& a = reading_;
  const EnvReading& p = env_pub_;
  if (a.valid_climate != p.valid_climate || a.valid_iaq != p.valid_iaq ||
      a.iaq_accuracy != p.iaq_accuracy || a.ventilate != p.ventilate ||
      a.humidify != p.humidify) {
    return true;
  }
  if (a.valid_climate &&
      (moved(a.t_c, p.t_c, 0.2) || moved(a.rh_pct, p.rh_pct, 1.0) ||
       moved(a.p_pa, p.p_pa, 50.0))) {
    return true;
  }
  if (a.valid_iaq && moved(a.iaq, p.iaq, 10.0)) return true;
  if (std::isfinite(a.gas_ohm) && std::isfinite(p.gas_ohm)) {
    return std::fabs(static_cast<double>(a.gas_ohm) - p.gas_ohm) >=
           0.1 * std::fabs(static_cast<double>(p.gas_ohm));
  }
  return moved(a.gas_ohm, p.gas_ohm, 0.0);
}

bool Bridge::env_wanted(uint64_t now) const {
  if (!have_env_pub_) return true;
  if (env_gap_.ready(now) && env_significant()) return true;
  return env_interval_.ready(now);
}

uint64_t Bridge::env_due_us() const {
  if (!have_env_pub_) return 0;
  return env_significant() ? env_gap_.ready_at() : env_interval_.ready_at();
}

// Online only while readings flow: a retained document from an earlier boot
// must not look current in the seconds before the first new reading.
Bridge::EnvAvail Bridge::env_avail_wanted() const {
  return sensor_present_ && have_reading_ ? EnvAvail::Online
                                          : EnvAvail::Offline;
}

bool Bridge::send_env_availability(uint64_t now) {
  const EnvAvail want = env_avail_wanted();
  if (env_avail_pub_ == want) return true;
  if (!send(topics_.env_availability,
            want == EnvAvail::Online ? kOnline : kOffline, 1, true, now)) {
    return false;
  }
  env_avail_pub_ = want;
  return true;
}

bool Bridge::send_env(uint64_t now) {
  if (loss_pending_) {
    if (!send_doc(topics_.env_state, now, [&](json::Writer& w) {
          return write_env_loss(w, env_seq_ + 1, features_.has_iaq());
        })) {
      return false;
    }
    ++env_seq_;
    loss_pending_ = false;
    have_env_pub_ = false;
  }
  if (!send_env_availability(now)) return false;
  if (!reading_new_ || !sensor_present_ || !env_wanted(now)) return true;

  EnvDocInput in;
  in.reading = &reading_;
  in.seq = env_seq_ + 1;
  in.altitude_m = altitude_m_;
  in.has_iaq = features_.has_iaq();
  if (epoch_anchor_s_) {
    const int64_t delta_us =
        static_cast<int64_t>(reading_.at_us - epoch_anchor_us_);
    in.ts = *epoch_anchor_s_ +
            floor_div(delta_us, static_cast<int64_t>(kMicro));
  }
  if (!send_doc(topics_.env_state, now, [&](json::Writer& w) {
        return write_env_state(w, in);
      })) {
    return false;
  }
  ++env_seq_;
  env_pub_ = reading_;
  have_env_pub_ = true;
  reading_new_ = false;
  env_gap_.mark(now);
  env_interval_.mark(now);
  return true;
}

}  // namespace e4m::mqtt_bridge
