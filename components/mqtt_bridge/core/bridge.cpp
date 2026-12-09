#include "e4m/mqtt_bridge/bridge.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "e4m/mqtt_bridge/product_commands.hpp"
#include "e4m/mqtt_bridge/product_payloads.hpp"
#include "e4m/outdoor/temperature.hpp"

namespace e4m::mqtt_bridge {
namespace {

constexpr uint64_t kMicro = 1000000ull;
constexpr size_t kMaxLogLine = 256;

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
  return a.discovery == b.discovery && a.heat_supported == b.heat_supported &&
         a.min_c == b.min_c && a.max_c == b.max_c && a.step == b.step &&
         a.sensor_kind == b.sensor_kind && a.bsec2 == b.bsec2 &&
         a.altitude_set == b.altitude_set;
}

bool hex6(std::string_view s) {
  if (s.size() != 6) return false;
  for (char c : s) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                    (c >= 'A' && c <= 'F');
    if (!ok) return false;
  }
  return true;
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

Bridge::Bridge(ITransport& tx, ICommandSink& sink, ISysInfo& sys)
    : tx_(tx), sink_(sink), sys_(sys) {}

// ---- configuration ---------------------------------------------------------

ConfigStatus Bridge::configure(const MqttConfig& cfg) {
  Topics t;
  const TopicError te = t.build(cfg.base_topic_template, cfg.hostname);
  if (te == TopicError::BadHostname) return ConfigStatus::BadHostname;
  if (te != TopicError::None) return ConfigStatus::BadBaseTopic;
  if (!hex6(cfg.node_id)) return ConfigStatus::BadNodeId;

  ConfigStatus status = ConfigStatus::Ok;
  const bool prefix_ok =
      check_topic_path(cfg.discovery_prefix, kMaxDiscoveryPrefix) ==
      TopicError::None;
  if (!prefix_ok) status = ConfigStatus::BadDiscoveryPrefix;

  const EntityFeatures old_features = features_;
  const FixedText<kMaxHostname> old_host = hostname_;
  const FixedText<6> old_node = node_;
  const FixedText<32> old_fw = fw_;
  const FixedText<kMaxDiscoveryPrefix> old_prefix = prefix_;
  const FixedText<kMaxOutdoorTopic> old_out = out_topic_;
  const bool was_valid = valid_;
  const bool base_changed =
      was_valid && (topics_.base.view() != t.base.view() ||
                    old_host.view() != cfg.hostname);

  topics_ = t;
  hostname_.assign(cfg.hostname);
  node_.assign(cfg.node_id);
  device_id_.assign("e4m_");
  device_id_.append(cfg.node_id);
  fw_.assign(cfg.fw_version.substr(0, 32));
  prefix_.assign(prefix_ok ? cfg.discovery_prefix : std::string_view());

  features_.discovery = cfg.discovery && prefix_ok;
  features_.heat_supported = cfg.heat_supported;
  features_.min_c = std::min(cfg.min_c, cfg.max_c);
  features_.max_c = std::max(cfg.min_c, cfg.max_c);
  features_.step = cfg.step == 0.5f ? 0.5f : 1.0f;
  features_.sensor_kind =
      observed_kind_ != SensorKind::None ? observed_kind_ : cfg.sensor_kind;
  features_.bsec2 = cfg.bsec2;
  features_.altitude_set = cfg.altitude_m.has_value();
  altitude_m_ = cfg.altitude_m;
  env_interval_s_ = std::clamp<uint16_t>(cfg.env_interval_s,
                                         kEnvIntervalMinS, kEnvIntervalMaxS);
  env_interval_.set_period(env_interval_s_ * kMicro);
  configure_outdoor(cfg, status);
  valid_ = true;

  if (base_changed && connected_) reconnect_required_ = true;
  // Only a topic to listen to needs the broker to be told again.
  if (was_valid && connected_ && !out_topic_.view().empty() &&
      old_out.view() != out_topic_.view()) {
    reconnect_required_ = true;
  }
  if (was_valid && old_prefix.view() != prefix_.view()) disc_.forget();
  const bool discovery_changed =
      !was_valid || !same_features(old_features, features_) ||
      old_host.view() != hostname_.view() || old_node.view() != node_.view() ||
      old_fw.view() != fw_.view() || old_prefix.view() != prefix_.view();
  if (discovery_changed && !reconnect_required_) restart_discovery();
  return status;
}

void Bridge::configure_outdoor(const MqttConfig& cfg, ConfigStatus& status) {
  out_topic_.clear();
  out_path_.clear();
  out_fahrenheit_ = cfg.out_fahrenheit;
  if (cfg.out_topic.empty()) return;
  if (!outdoor_topic_ok(cfg.out_topic, topics_.base.view())) {
    if (status == ConfigStatus::Ok) status = ConfigStatus::BadOutdoorTopic;
    return;
  }
  if (!out_path_.assign(cfg.out_path)) {
    if (status == ConfigStatus::Ok) status = ConfigStatus::BadOutdoorPath;
    return;
  }
  out_topic_.assign(cfg.out_topic);
}

Lwt Bridge::lwt() const {
  Lwt l;
  l.topic = topics_.availability.view();
  l.payload = kOffline;
  return l;
}

DiscoveryContext Bridge::discovery_context() const {
  DiscoveryContext c;
  c.prefix = prefix_.view();
  c.node = node_.view();
  c.base = topics_.base.view();
  c.device = {device_id_.view(), hostname_.view(), kManufacturer, kModel,
              fw_.view()};
  return c;
}

void Bridge::restart_discovery() {
  if (connected_ && (phase_ == Phase::Discovery || phase_ == Phase::Running)) {
    disc_.start();
  }
}

// ---- lifecycle -------------------------------------------------------------

void Bridge::reset_transient() {
  result_head_ = 0;
  result_count_ = 0;
  pending_id_count_ = 0;
  disc_.cancel();
  env_avail_pub_ = EnvAvail::Unknown;
  have_env_pub_ = false;
  loss_pending_ = false;
  reading_new_ = false;
  state_immediate_ = false;
  state_slow_ = false;
  sys_dirty_ = false;
  coalesce_.reset();
  heartbeat_.reset();
  env_gap_.reset();
  env_interval_.reset();
  sys_pub_.reset();
  fail_until_ = 0;
  sub_index_ = 0;
}

void Bridge::on_rebooting() { rebooting_ = true; }

void Bridge::on_reboot_cancelled() {
  if (!rebooting_) return;
  rebooting_ = false;
  offline_sent_ = false;
  if (connected_) {
    reset_transient();
    phase_ = Phase::Online;
  }
}

void Bridge::on_link(bool connected) {
  reset_transient();
  if (connected && valid_) {
    connected_ = true;
    phase_ = Phase::Online;
  } else {
    connected_ = false;
    phase_ = Phase::Idle;
    reconnect_required_ = false;
  }
}

void Bridge::note_failure(uint64_t now) {
  ++stats_.publish_failures;
  fail_until_ = now + kRetryGapUs;
}

bool Bridge::send(const Topic& topic, std::string_view payload, uint8_t qos,
                  bool retain, uint64_t now) {
  if (!tx_.publish(topic.view(), payload, qos, retain)) {
    note_failure(now);
    return false;
  }
  fail_until_ = 0;
  return true;
}

void Bridge::begin_running() {
  phase_ = Phase::Running;
  state_immediate_ = true;
  sys_dirty_ = true;
  if (have_reading_ && sensor_present_) {
    reading_new_ = true;
    have_env_pub_ = false;
  } else if (sensor_known_ && !sensor_present_) {
    loss_pending_ = true;
  }
}

DiscoverySequencer::Step Bridge::run_discovery(uint64_t now) {
  const ProductCatalog cat(features_);
  const DiscoveryContext ctx = discovery_context();
  const auto step = disc_.step(tx_, cat, ctx, scratch_.data(), scratch_.size());
  stats_.build_failures = disc_.build_failures();
  if (step == DiscoverySequencer::Step::Failed) {
    note_failure(now);
  } else if (step != DiscoverySequencer::Step::Idle) {
    fail_until_ = 0;
  }
  return step;
}

void Bridge::tick(uint64_t now) {
  if (!valid_ || !connected_) return;
  if (rebooting_) {
    if (!offline_sent_ &&
        send(topics_.availability, kOffline, 1, true, now)) {
      offline_sent_ = true;
    }
    return;
  }
  if (reconnect_required_) return;

  if (phase_ == Phase::Online) {
    if (!send(topics_.availability, kOnline, 1, true, now)) return;
    phase_ = Phase::Subscribe;
    sub_index_ = 0;
  }
  if (phase_ == Phase::Subscribe) {
    const std::string_view subs[kSubCount] = {
        topics_.hvac_set.view(), topics_.hvac_remote_temp.view(),
        topics_.sys_set.view(), out_topic_.view()};
    const size_t total = out_topic_.view().empty() ? kSubCount - 1 : kSubCount;
    while (sub_index_ < total) {
      if (!tx_.subscribe(subs[sub_index_], 1)) {
        note_failure(now);
        return;
      }
      ++sub_index_;
    }
    disc_.start();
    phase_ = Phase::Discovery;
  }
  if (phase_ == Phase::Discovery) {
    const auto step = run_discovery(now);
    if (step == DiscoverySequencer::Step::Sent ||
        step == DiscoverySequencer::Step::Failed) {
      return;
    }
    begin_running();
  }

  if (disc_.active() &&
      run_discovery(now) == DiscoverySequencer::Step::Failed) {
    return;
  }
  if (!send_results(now)) return;
  if (hvac_state_due(now) && !send_hvac_state(now)) return;
  if (!send_env(now)) return;
  if ((sys_dirty_ || sys_pub_.ready(now)) && !send_sys_state(now)) return;
}

// ---- inbound ---------------------------------------------------------------

uint32_t Bridge::next_cmd_id() {
  return kMqttCmdIdBase + (cmd_counter_++ & 0x7FFFFFFFu);
}

void Bridge::remember_id(uint32_t id) {
  if (pending_id_count_ == kPendingIdCap) {
    std::copy(pending_ids_.begin() + 1, pending_ids_.end(),
              pending_ids_.begin());
    --pending_id_count_;
  }
  pending_ids_[pending_id_count_++] = id;
}

bool Bridge::forget_id(uint32_t id) {
  for (size_t i = 0; i < pending_id_count_; ++i) {
    if (pending_ids_[i] != id) continue;
    std::copy(pending_ids_.begin() + i + 1,
              pending_ids_.begin() + pending_id_count_,
              pending_ids_.begin() + i);
    --pending_id_count_;
    return true;
  }
  return false;
}

void Bridge::queue_result(uint32_t id, ErrCode err) {
  if (result_count_ == kResultCap) {
    result_head_ = (result_head_ + 1) % kResultCap;
    --result_count_;
    ++stats_.results_dropped;
  }
  results_[(result_head_ + result_count_) % kResultCap] = {id, err};
  ++result_count_;
}

void Bridge::log_line(std::string_view line) {
  if (!dbg_log_ || !connected_ || phase_ != Phase::Running) return;
  tx_.publish(topics_.debug_log.view(), line.substr(0, kMaxLogLine), 0, false);
}

void Bridge::on_message(std::string_view topic, std::string_view payload,
                        bool retained) {
  if (!valid_ || !connected_ || rebooting_) return;
  if (retained) {
    ++stats_.retained_ignored;
    return;
  }
  const bool is_set = topic == topics_.hvac_set.view();
  const bool is_remote = topic == topics_.hvac_remote_temp.view();
  const bool is_sys = topic == topics_.sys_set.view();
  const bool is_outdoor =
      !out_topic_.view().empty() && topic == out_topic_.view();
  if (!is_set && !is_remote && !is_sys && !is_outdoor) {
    ++stats_.unknown_topic;
    return;
  }
  if (payload.size() > kMaxCommandBytes) {
    ++stats_.oversize_dropped;
    return;
  }
  if (is_set) handle_hvac_set(payload);
  if (is_remote) handle_remote_temp(payload);
  if (is_sys) handle_sys_set(payload);
  if (is_outdoor) handle_outdoor(payload);
}

uint32_t Bridge::take_oversize_notice(uint64_t now_us) {
  const uint32_t fresh = stats_.oversize_dropped - oversize_noticed_;
  if (fresh == 0 || !oversize_notice_.ready(now_us)) return 0;
  oversize_noticed_ = stats_.oversize_dropped;
  oversize_notice_.mark(now_us);
  return fresh;
}

void Bridge::handle_hvac_set(std::string_view payload) {
  const HvacSetParse p = parse_hvac_set(payload);
  const uint32_t id = next_cmd_id();
  if (p.error != CmdParseError::None) {
    ++stats_.hvac_set_rejected;
    queue_result(id, p.error == CmdParseError::Json ? ErrCode::Json
                                                    : ErrCode::Invalid);
    log_line(p.error == CmdParseError::Json ? "hvac/set rejected: json"
                                            : "hvac/set rejected: invalid");
    return;
  }
  remember_id(id);
  ++stats_.hvac_set_accepted;
  sink_.submit_hvac(HvacSetCmd{id, CmdOrigin::Mqtt, p.patch});
}

void Bridge::handle_remote_temp(std::string_view payload) {
  const RemoteTempParse p = parse_remote_temp(payload);
  if (p.error != CmdParseError::None) {
    ++stats_.remote_temp_rejected;
    // `range` is answered as REST does; other rejects are only counted.
    if (p.error == CmdParseError::Range) {
      queue_result(next_cmd_id(), ErrCode::Range);
    }
    log_line("hvac/remote_temp rejected");
    return;
  }
  ++stats_.remote_temp_accepted;
  sink_.submit_remote_temp(RemoteTempCmd{CmdOrigin::Mqtt, p.clear, p.value_c});
}

void Bridge::handle_outdoor(std::string_view payload) {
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

void Bridge::handle_sys_set(std::string_view payload) {
  const SysSetParse p = parse_sys_set(payload);
  if (p.error != CmdParseError::None) {
    ++stats_.sys_set_rejected;
    log_line("sys/set rejected");
    return;
  }
  ++stats_.sys_set_accepted;
  if (p.mqtt_log || p.packets) {
    if (p.mqtt_log) dbg_log_ = *p.mqtt_log;
    if (p.packets) dbg_packets_ = *p.packets;
    sink_.set_debug(p.mqtt_log, p.packets);
  }
  if (p.reboot) sink_.request_reboot();
}

void Bridge::on_hvac_result(const HvacCmdResult& r) {
  if (!forget_id(r.cmd_id) || !connected_) return;
  ErrCode err = ErrCode::None;
  if (r.result != CmdResult::Applied) {
    switch (r.reason) {
      case CmdReason::Range: err = ErrCode::Range; break;
      case CmdReason::Unsupported: err = ErrCode::Unsupported; break;
      case CmdReason::Link: err = ErrCode::Link; break;
      case CmdReason::Timeout: err = ErrCode::Timeout; break;
      case CmdReason::Mismatch: err = ErrCode::Mismatch; break;
      case CmdReason::Busy: err = ErrCode::Busy; break;
      case CmdReason::Invalid:
      case CmdReason::None: err = ErrCode::Invalid; break;
    }
  }
  queue_result(r.cmd_id, err);
}

bool Bridge::send_results(uint64_t now) {
  while (result_count_ > 0) {
    const PendingResult pr = results_[result_head_];
    std::string_view token;
    switch (pr.err) {
      case ErrCode::None: break;
      case ErrCode::Json: token = "json"; break;
      case ErrCode::Invalid: token = "invalid"; break;
      case ErrCode::Range: token = "range"; break;
      case ErrCode::Unsupported: token = "unsupported"; break;
      case ErrCode::Link: token = "link"; break;
      case ErrCode::Timeout: token = "timeout"; break;
      case ErrCode::Mismatch: token = "mismatch"; break;
      case ErrCode::Busy: token = "busy"; break;
    }
    json::Writer w(scratch_.data(), kMaxStatePayload + 1);
    if (write_result(w, {pr.id, pr.err == ErrCode::None, token})) {
      if (!send(topics_.hvac_result, w.view(), 1, false, now)) return false;
    } else {
      ++stats_.build_failures;
    }
    result_head_ = (result_head_ + 1) % kResultCap;
    --result_count_;
  }
  return true;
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
  json::Writer w(scratch_.data(), kMaxStatePayload + 1);
  const HvacStateView v{hvac_link_, have_settings_ ? &settings_ : nullptr,
                        have_status_ ? &status_ : nullptr};
  const bool built = write_hvac_state(w, v);
  if (!built) {
    ++stats_.build_failures;  // cannot happen within 512 B; never spin on it
  } else if (!send(topics_.hvac_state, w.view(), 0, true, now)) {
    return false;
  }
  state_immediate_ = false;
  state_slow_ = false;
  coalesce_.mark(now);
  heartbeat_.mark(now);
  return true;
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
    json::Writer w(scratch_.data(), kMaxStatePayload + 1);
    if (write_env_loss(w, env_seq_ + 1, features_.has_iaq())) {
      if (!send(topics_.env_state, w.view(), 0, true, now)) return false;
      ++env_seq_;
    } else {
      ++stats_.build_failures;
    }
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
  json::Writer w(scratch_.data(), kMaxStatePayload + 1);
  if (!write_env_state(w, in)) {
    ++stats_.build_failures;
    reading_new_ = false;
    return true;
  }
  if (!send(topics_.env_state, w.view(), 0, true, now)) return false;
  ++env_seq_;
  env_pub_ = reading_;
  have_env_pub_ = true;
  reading_new_ = false;
  env_gap_.mark(now);
  env_interval_.mark(now);
  return true;
}

// ---- system ----------------------------------------------------------------

void Bridge::on_net_up(uint32_t ip4, int8_t rssi) {
  if (!ip4_ || *ip4_ != ip4) sys_dirty_ = true;
  ip4_ = ip4;
  rssi_ = rssi;
}

void Bridge::on_net_down() {
  ip4_.reset();
  rssi_.reset();
}

void Bridge::on_rssi(int8_t rssi) { rssi_ = rssi; }

bool Bridge::send_sys_state(uint64_t now) {
  const SysInfo si = sys_.read();
  SysStateView v;
  v.fw = fw_.view();
  v.ip4 = ip4_;
  if (rssi_) v.rssi = *rssi_;
  v.uptime_s = now / kMicro;
  v.heap_free = si.heap_free;
  v.reset = si.reset.substr(0, 24);
  json::Writer w(scratch_.data(), kMaxStatePayload + 1);
  if (!write_sys_state(w, v)) {
    ++stats_.build_failures;
  } else if (!send(topics_.sys_state, w.view(), 0, true, now)) {
    return false;
  }
  sys_dirty_ = false;
  sys_pub_.mark(now);
  return true;
}

// ---- debug streams ---------------------------------------------------------

void Bridge::set_debug_flags(bool mqtt_log, bool packets) {
  dbg_log_ = mqtt_log;
  dbg_packets_ = packets;
}

void Bridge::on_debug_log(std::string_view line) {
  log_line(line);
}

void Bridge::on_hvac_packet(const HvacPacket& p) {
  if (!dbg_packets_ || !connected_ || phase_ != Phase::Running) return;
  json::Writer w(scratch_.data(), kMaxStatePayload + 1);
  if (!write_packet(w, p)) return;
  tx_.publish(topics_.debug_packets.view(), w.view(), 0, false);
}

// ---- scheduling ------------------------------------------------------------

uint64_t Bridge::next_due_us() const {
  if (!valid_ || !connected_) return UINT64_MAX;
  if (rebooting_) return offline_sent_ ? UINT64_MAX : fail_until_;
  if (reconnect_required_) return UINT64_MAX;
  if (phase_ != Phase::Running) return fail_until_;
  uint64_t t = UINT64_MAX;
  auto want = [&t, this](uint64_t when) {
    t = std::min(t, std::max(when, fail_until_));
  };
  if (disc_.active() || results_pending() || loss_pending_ ||
      state_immediate_ || sys_dirty_ || env_avail_pub_ != env_avail_wanted()) {
    want(0);
  }
  if (state_slow_) want(coalesce_.ready_at());
  want(heartbeat_.ready_at());
  want(sys_pub_.ready_at());
  if (reading_new_ && sensor_present_) want(env_due_us());
  return t;
}

}  // namespace e4m::mqtt_bridge
