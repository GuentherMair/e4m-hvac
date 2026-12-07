#include "e4m/net/net_state.hpp"

#include <algorithm>

namespace e4m::net {

NetStateMachine::NetStateMachine(const IClock& clock, IWifi& wifi,
                                 INetSink& sink, IRandom& rng)
    : clock_(clock), wifi_(wifi), sink_(sink), backoff_(rng) {}

bool NetStateMachine::setup_active_at(uint64_t now) const {
  return window_end_ != 0 && now < window_end_;
}

bool NetStateMachine::setup_active() const {
  return booted_ && setup_active_at(clock_.now_us());
}

uint64_t NetStateMachine::setup_expires_at_us() const {
  return setup_active() ? window_end_ : 0;
}

NetStateMachine::State NetStateMachine::state() const {
  if (!booted_) return State::Boot;
  if (ap_on_) return sta_enabled_ ? State::ApSta : State::SetupAp;
  return up_ ? State::StaUp : State::StaConnecting;
}

uint64_t NetStateMachine::next_due_us() const {
  if (!booted_) return kNever;
  return std::min({retry_at_, connect_deadline_, escalate_at_,
                   window_end_ != 0 ? window_end_ : kNever,
                   ap_hold_end_ != 0 ? ap_hold_end_ : kNever});
}

void NetStateMachine::on_boot(const NetConfig& cfg, const Mac& mac) {
  if (booted_) return;
  booted_ = true;
  mac_ = mac;
  const uint64_t now = clock_.now_us();
  apply_config(cfg, now);
  if (!admin_set_) {  // unclaimed: power-on opens the same window as a press
    window_end_ = now + kSetupWindowUs;
    boot_window_ = true;
  }
  service();
}

void NetStateMachine::on_config_changed(const NetConfig& cfg) {
  if (!booted_) return;
  apply_config(cfg, clock_.now_us());
  service();
}

bool NetStateMachine::on_setup_saved(const NetConfig& cfg) {
  if (!booted_) return false;
  const uint64_t now = clock_.now_us();
  if (!setup_active_at(now)) return false;
  apply_config(cfg, now);
  setup_pending_ = true;
  ap_wait_ = sta_enabled_;
  service();
  return true;
}

void NetStateMachine::on_sta_connected() {
  if (booted_ && sta_enabled_ && outstanding_) associated_ = true;
}

void NetStateMachine::on_got_ip(uint32_t ip4, int8_t rssi) {
  if (!booted_ || !sta_enabled_) return;
  if (up_) {
    if (ip4 != ip4_) {
      ip4_ = ip4;
      sink_.sta_up(ip4, rssi);
    }
    return;
  }
  if (!outstanding_) return;  // stale: the attempt was cancelled
  outstanding_ = false;
  associated_ = false;
  connect_deadline_ = kNever;
  retry_at_ = kNever;
  escalate_at_ = kNever;
  escalated_ = false;
  up_ = true;
  ip4_ = ip4;
  backoff_.reset();
  last_down_.reset();
  sink_.sta_up(ip4, rssi);
  service();
}

void NetStateMachine::on_sta_disconnected(NetDownReason reason) {
  if (!booted_ || !sta_enabled_) return;
  const uint64_t now = clock_.now_us();
  if (up_) {
    up_ = false;
    ip4_ = 0;
    sink_.sta_down(reason);
    last_down_ = reason;
    retry_at_ = now;  // first retry at once, backoff only after it fails
    escalate_at_ = now + kApEscalationUs;
  } else if (outstanding_) {
    fail_attempt(reason, now, false);
  } else {
    return;
  }
  service();
}

void NetStateMachine::on_button_setup() {
  if (!booted_) return;
  window_end_ = clock_.now_us() + kSetupWindowUs;
  boot_window_ = false;
  setup_pending_ = false;
  ap_wait_ = false;
  ap_hold_end_ = 0;
  service();
}

NetStateMachine::ScanStart NetStateMachine::request_scan() {
  const uint64_t now = clock_.now_us();
  if (!booted_ || !setup_active_at(now)) return ScanStart::NotInSetupMode;
  if (!scan_limiter_.try_start(now)) return ScanStart::RateLimited;
  wifi_.start_scan();
  return ScanStart::Started;
}

void NetStateMachine::tick() { service(); }

void NetStateMachine::apply_config(const NetConfig& cfg, uint64_t now) {
  const bool valid =
      is_valid_sta_ssid(cfg.ssid) && is_valid_sta_psk(cfg.psk);
  const bool same = sta_enabled_ && valid && ssid_.view() == cfg.ssid &&
                    psk_.view() == cfg.psk;
  admin_set_ = cfg.admin_password_set || cfg.auth_fault;
  auth_fault_ = cfg.auth_fault;
  // An unusable record opens setup by button only: end a power-on window.
  if (cfg.auth_fault && boot_window_) window_end_ = 0;
  if (same) return;

  const bool was_up = up_;
  if (outstanding_ || up_) wifi_.stop_sta();
  up_ = false;
  outstanding_ = false;
  associated_ = false;
  ip4_ = 0;
  retry_at_ = kNever;
  connect_deadline_ = kNever;
  escalate_at_ = kNever;
  escalated_ = false;
  backoff_.reset();
  last_down_.reset();
  if (was_up) {
    sink_.sta_down(NetDownReason::Other);
    last_down_ = NetDownReason::Other;
  }

  sta_enabled_ = valid;
  ssid_.assign(valid ? cfg.ssid : std::string_view());
  psk_.assign(valid ? cfg.psk : std::string_view());
  if (valid) {
    retry_at_ = now;
    escalate_at_ = now + kApEscalationUs;
  }
}

void NetStateMachine::begin_connect(uint64_t now) {
  retry_at_ = kNever;
  outstanding_ = true;
  associated_ = false;
  connect_deadline_ = now + kConnectTimeoutUs;
  wifi_.start_sta(ssid_.view(), psk_.view());
}

void NetStateMachine::fail_attempt(NetDownReason reason, uint64_t now,
                                   bool cancel) {
  outstanding_ = false;
  associated_ = false;
  connect_deadline_ = kNever;
  ap_wait_ = false;  // the saved attempt gave up
  if (cancel) wifi_.stop_sta();
  retry_at_ = now + backoff_.next_delay_us();
  report_down(reason);
}

void NetStateMachine::report_down(NetDownReason reason) {
  if (last_down_ && *last_down_ == reason) return;
  last_down_ = reason;
  sink_.sta_down(reason);
}

void NetStateMachine::service() {
  if (!booted_) return;
  const uint64_t now = clock_.now_us();

  if (window_end_ != 0 && now >= window_end_) {
    window_end_ = 0;
    setup_pending_ = false;
  }
  if (ap_hold_end_ != 0 && now >= ap_hold_end_) ap_hold_end_ = 0;
  if (outstanding_ && now >= connect_deadline_) {
    // No IP in time: associated means DHCP trouble, else no AP answered.
    fail_attempt(associated_ ? NetDownReason::Other : NetDownReason::NoAp, now,
                 true);
  }
  if (sta_enabled_ && !up_ && !outstanding_ && retry_at_ <= now)
    begin_connect(now);
  if (sta_enabled_ && !up_ && !escalated_ && now >= escalate_at_) {
    escalated_ = true;
    escalate_at_ = kNever;
  }
  if (up_ && ap_wait_) {
    ap_wait_ = false;
    ap_hold_end_ = now + kSetupDoneGraceUs;
  }
  if (up_ && setup_pending_) {
    setup_pending_ = false;
    if (window_end_ != 0 && window_end_ > now + kSetupDoneGraceUs)
      window_end_ = now + kSetupDoneGraceUs;
  }
  reconcile(now);
}

void NetStateMachine::reconcile(uint64_t now) {
  const bool active = setup_active_at(now);
  // Unclaimed devices keep the AP, so the owner can always reach them. A save
  // near the window's end keeps it (not the setup routes) for its result.
  const bool saving = ap_wait_ || ap_hold_end_ != 0;
  const bool want_ap =
      active || saving || !admin_set_ || !sta_enabled_ || escalated_;
  if (want_ap && !ap_on_) {
    const auto ssid = setup_ap_ssid(mac_);
    const auto psk = setup_ap_password(mac_);
    wifi_.start_ap(ssid.view(), psk.view(), 0);
    ap_on_ = true;
    sink_.ap_up();
  } else if (!want_ap && ap_on_) {
    wifi_.stop_ap();
    ap_on_ = false;
    sink_.ap_down();
  }

  const uint64_t expiry = active ? window_end_ : 0;
  if (!setup_reported_ || active != setup_report_active_ ||
      expiry != setup_report_expiry_) {
    setup_reported_ = true;
    setup_report_active_ = active;
    setup_report_expiry_ = expiry;
    sink_.setup_mode(active, expiry);
  }
}

}  // namespace e4m::net
