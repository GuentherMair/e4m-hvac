#include "e4m/hvac/hvac.hpp"

#include <algorithm>
#include <cstring>

#include "e4m/cn105/encode.hpp"
#include "e4m/cn105/maps.hpp"

namespace e4m::hvac {

namespace {

constexpr uint64_t us(uint32_t ms) { return uint64_t{ms} * timing::kUsPerMs; }

constexpr std::array<cn105::InfoType, 3> kRotation{{
    cn105::InfoType::Settings,
    cn105::InfoType::RoomTemp,
    cn105::InfoType::Status,
}};

bool same_float(float a, float b) { return a == b || (a != a && b != b); }

bool same_settings(const HvacSettings& a, const HvacSettings& b) {
  return a.power == b.power && a.mode == b.mode &&
         a.setpoint_c == b.setpoint_c && a.fan == b.fan &&
         a.vane == b.vane && a.wide_vane == b.wide_vane && a.isee == b.isee;
}

bool same_status(const HvacStatus& a, const HvacStatus& b) {
  return same_float(a.room_temp_c, b.room_temp_c) &&
         a.operating == b.operating && a.compressor_hz == b.compressor_hz &&
         a.remote_active == b.remote_active;
}

}  // namespace

Hvac::Hvac(IUart& uart, IHvacSink& sink) : uart_(uart), sink_(sink) {}

// ---- public ---------------------------------------------------------------

void Hvac::start(uint64_t now) {
  if (state_ != State::Idle) return;
  floor_us_ = std::max(floor_us_, now);
  state_ = State::Connecting;
  attempt_ = 0;
  begin_attempt(floor_us_);
}

void Hvac::tick(uint64_t now) {
  now = floor_us_ = std::max(floor_us_, now);
  apply_remote_inbox(now);
  if (state_ == State::Idle) return;
  drain_rx(now);
  remote_housekeeping(now);
  if (state_ == State::Connecting) {
    connecting_step(now);
  } else if (state_ == State::Connected) {
    connected_step(now);
  }
}

uint64_t Hvac::next_due_us() const {
  if (inbox_.pending) return 0;
  uint64_t due = kNever;
  switch (state_) {
    case State::Idle:
    case State::Lost:
      return kNever;
    case State::Connecting:
      due = phase_end_;
      break;
    case State::Connected:
      due = connected_due();
      break;
  }
  if (remote_value_) due = std::min(due, remote_deadline_);
  return due;
}

Limits Hvac::limits() const {
  Limits l = limits_;
  l.extended = extended_;
  return l;
}

Snapshot Hvac::snapshot() const {
  Snapshot s;
  s.state = state_;
  s.link = state_ == State::Connected;
  s.settings_valid = settings_ever_;
  s.status_valid = status_ever_;
  s.stale = !s.link && (settings_ever_ || status_ever_);
  s.settings = settings_;
  s.status = status_;
  s.limits = limits();
  s.wide_vane_adj = wide_vane_adj_;
  s.baud = baud_;
  s.pending_cmds = static_cast<uint8_t>(qn_ + txn_.n_ids);
  return s;
}

Counters Hvac::counters() const {
  Counters c = counters_;
  c.decoder = decoder_.counters();
  return c;
}

void Hvac::set_limits(const Limits& limits) { limits_ = limits; }

// ---- link -----------------------------------------------------------------

uint32_t Hvac::baud_for_attempt(uint32_t attempt) const {
  const uint32_t pref = known_baud_ ? known_baud_ : timing::kBaudPrimary;
  const uint32_t other = pref == timing::kBaudPrimary ? timing::kBaudFallback
                                                      : timing::kBaudPrimary;
  if (attempt < timing::kAttemptsBeforeFallback) return pref;
  return ((attempt - timing::kAttemptsBeforeFallback) % 2 == 0) ? other : pref;
}

void Hvac::begin_attempt(uint64_t now) {
  baud_ = baud_for_attempt(attempt_);
  uart_.set_baud(baud_);
  uart_.flush_rx();
  decoder_.reset();
  phase_ = Phase::Settle;
  phase_end_ = now + us(timing::kConnectSettleMs);
  ++counters_.connect_attempts;
}

void Hvac::connecting_step(uint64_t now) {
  if (now < phase_end_) return;
  switch (phase_) {
    case Phase::Settle: {
      const auto p = cn105::encode_connect_request();
      send_raw(p.data(), p.size(), now);
      phase_ = Phase::WaitReply;
      phase_end_ = now + us(timing::kConnectWaitMs);
      break;
    }
    case Phase::WaitReply:
      fail_attempt(now);
      break;
    case Phase::Backoff:
      begin_attempt(now);
      break;
  }
}

void Hvac::fail_attempt(uint64_t now) {
  const size_t idx = std::min<size_t>(attempt_, timing::kBackoffMs.size() - 1);
  ++attempt_;
  phase_ = Phase::Backoff;
  phase_end_ = now + us(timing::kBackoffMs[idx]);
}

void Hvac::enter_connected(uint64_t now) {
  state_ = State::Connected;
  known_baud_ = baud_;
  attempt_ = 0;
  inflight_ = {};
  misses_ = 0;
  last_rx_ = now;
  rot_ = 1;  // the forced settings request stands in for step 0
  need_first_settings_ = true;
  have_settings_ = false;
  status_pub_at_ = now;
  if (remote_value_) remote_dirty_ = true;
  if (!remote_value_ && remote_unit_on_) remote_disable_ = true;
  sink_.link(true);
}

void Hvac::republish() {
  if (state_ == State::Idle) return;
  sink_.link(state_ == State::Connected);
  if (settings_ever_) sink_.settings(settings_pub_);
  if (status_ever_) sink_.status(status_pub_);
}

void Hvac::lose_link(uint64_t now) {
  state_ = State::Lost;
  inflight_ = {};
  have_settings_ = false;
  need_first_settings_ = false;
  fail_all(CmdResult::Failed, CmdReason::Link);
  ++counters_.link_losses;
  sink_.link(false);
  state_ = State::Connecting;
  attempt_ = 0;
  begin_attempt(now);
}

// ---- receive --------------------------------------------------------------

void Hvac::drain_rx(uint64_t now) {
  std::array<uint8_t, 64> buf;
  // Bounded: a misbehaving port cannot keep one tick busy forever.
  for (int round = 0; round < 256; ++round) {
    const size_t n = std::min(uart_.read(buf.data(), buf.size()), buf.size());
    if (n == 0) return;
    for (size_t i = 0; i < n; ++i) {
      if (const auto f = decoder_.feed(buf[i])) on_frame(*f, now);
    }
  }
}

void Hvac::on_frame(const cn105::Frame& f, uint64_t now) {
  ++counters_.frames_rx;
  if (debug_) {
    const cn105::WireBytes w = cn105::serialize(f);
    emit_packet(PacketDir::Rx, w.data.data(), w.len, now);
  }
  if (state_ == State::Connecting) {
    if (phase_ == Phase::WaitReply && cn105::is_connect_reply(f)) {
      enter_connected(now);
    }
    return;
  }
  if (state_ != State::Connected) return;
  // Any valid frame is liveness, whatever its type.
  last_rx_ = now;
  misses_ = 0;
  if (cn105::is_set_ack(f)) {
    on_ack();
  } else if (f.type == cn105::type::kInfoReply) {
    on_info(f, now);
  }
}

void Hvac::on_ack() {
  if (inflight_.kind == Kind::Set) {
    inflight_ = {};
    txn_.phase = TxnPhase::AwaitReadback;
    txn_.rb_tries = 0;
  } else if (inflight_.kind == Kind::Remote) {
    inflight_ = {};
  } else {
    ++counters_.stray_acks;
  }
}

bool Hvac::take_info(uint8_t type, bool* readback) {
  const bool match = inflight_.kind == Kind::Info && inflight_.info == type;
  if (readback) *readback = match && inflight_.readback;
  if (match) inflight_ = {};
  return match;
}

void Hvac::on_info(const cn105::Frame& f, uint64_t now) {
  const auto t = cn105::info_type(f);
  if (!t) return;
  switch (*t) {
    case cn105::InfoType::Settings: {
      const auto r = cn105::decode_settings(f);
      if (!r) return;
      apply_settings(*r);
      bool readback = false;
      take_info(0x02, &readback);
      if (readback && txn_.phase == TxnPhase::AwaitReadback) {
        verify_readback(*r);
      }
      break;
    }
    case cn105::InfoType::RoomTemp: {
      const auto r = cn105::decode_room_temp(f);
      if (!r) return;
      counters_.unmapped_fields += r->unmapped;
      if (r->temp_c) status_.room_temp_c = *r->temp_c;
      take_info(0x03, nullptr);
      note_status(now, false);
      break;
    }
    case cn105::InfoType::Status: {
      const auto r = cn105::decode_status(f);
      if (!r) return;
      status_.operating = r->operating;
      status_.compressor_hz = r->compressor_hz;
      take_info(0x06, nullptr);
      note_status(now, false);
      break;
    }
    default:
      break;  // 04, 05, 09: liveness only
  }
}

void Hvac::apply_settings(const cn105::SettingsReply& r) {
  counters_.unmapped_fields += r.unmapped;
  if (!r.wide_vane) ++counters_.unmapped_wide_vane;
  if (r.power) settings_.power = *r.power;
  if (r.mode) settings_.mode = *r.mode;
  if (r.setpoint_c) settings_.setpoint_c = *r.setpoint_c;
  if (r.fan) settings_.fan = *r.fan;
  if (r.vane) settings_.vane = *r.vane;
  if (r.wide_vane) settings_.wide_vane = *r.wide_vane;
  if (r.isee) settings_.isee = *r.isee;
  if (r.extended_temp) extended_ = true;
  wide_vane_adj_ = r.wide_vane_adj;
  need_first_settings_ = false;
  have_settings_ = true;

  const bool first = !settings_ever_;
  settings_ever_ = true;
  if (first || !same_settings(settings_, settings_pub_) ||
      extended_ != ext_pub_) {
    settings_pub_ = settings_;
    if (extended_ != ext_pub_) sink_.extended_temp(extended_);
    ext_pub_ = extended_;
    sink_.settings(settings_);
  }
}

void Hvac::note_status(uint64_t now, bool force) {
  if (!force && status_ever_ && same_status(status_, status_pub_)) return;
  status_pub_ = status_;
  status_ever_ = true;
  status_pub_at_ = now;
  sink_.status(status_);
}

void Hvac::emit_packet(PacketDir dir, const uint8_t* data, size_t n,
                       uint64_t now) {
  HvacPacket p{};
  p.dir = dir;
  p.len = static_cast<uint8_t>(std::min<size_t>(n, sizeof(p.data)));
  std::memcpy(p.data, data, p.len);
  p.t_us = now;
  sink_.packet(p);
}

// ---- scheduler ------------------------------------------------------------

void Hvac::connected_step(uint64_t now) {
  if (inflight_.kind != Kind::None && now >= inflight_.deadline) {
    on_reply_timeout(now);
    if (state_ != State::Connected) return;
  }
  if (now - last_rx_ >= us(timing::kSilenceLostMs)) {
    lose_link(now);
    return;
  }
  service(now);
  if (status_ever_ && now >= status_pub_at_ + us(timing::kStatusKeepaliveMs)) {
    note_status(now, true);
  }
}

void Hvac::on_reply_timeout(uint64_t now) {
  const Kind kind = inflight_.kind;
  const bool readback = inflight_.readback;
  inflight_ = {};
  ++counters_.reply_timeouts;
  // The unit may not answer remote temperature at all: not a miss.
  if (kind == Kind::Remote) return;
  if (++misses_ >= timing::kMissesLost) {
    lose_link(now);
    return;
  }
  if (kind == Kind::Set) {
    if (txn_.sends < timing::kSendTries) {
      txn_.phase = TxnPhase::Ready;
    } else {
      complete_txn(CmdResult::Failed, CmdReason::Timeout);
    }
  } else if (kind == Kind::Info && readback) {
    if (++txn_.rb_tries >= timing::kReadbackTries) {
      complete_txn(CmdResult::Failed, CmdReason::Timeout);
    }
  }
}

Hvac::Plan Hvac::plan() const {
  if (state_ != State::Connected || inflight_.kind != Kind::None) return {};
  const uint64_t set_ok = last_send_ + us(timing::kMinSendGapMs);
  const uint64_t info_ok = last_send_ + us(timing::kInfoGapMs);

  Plan best{Act::Info, info_ok};
  if (const auto r = remote_due()) {
    const uint64_t due = std::max(*r, set_ok);
    if (due <= best.due) best = {Act::Remote, due};
  }
  const bool set_ready =
      txn_.phase == TxnPhase::Ready ||
      (txn_.phase == TxnPhase::Idle && qn_ > 0 && have_settings_);
  if (set_ready && set_ok <= best.due) best = {Act::Set, set_ok};
  return best;
}

uint64_t Hvac::connected_due() const {
  uint64_t due = last_rx_ + us(timing::kSilenceLostMs);
  if (inflight_.kind != Kind::None) {
    due = std::min(due, inflight_.deadline);
  } else {
    due = std::min(due, plan().due);
  }
  if (status_ever_) {
    due = std::min(due, status_pub_at_ + us(timing::kStatusKeepaliveMs));
  }
  return due;
}

void Hvac::service(uint64_t now) {
  // A pass may only consume queued commands without sending: loop again.
  for (int guard = 0; guard < 8 && state_ == State::Connected; ++guard) {
    if (inflight_.kind != Kind::None) return;
    const Plan p = plan();
    if (p.act == Act::None || p.due > now) return;
    switch (p.act) {
      case Act::Set:
        send_set(now);
        break;
      case Act::Remote:
        send_remote(now);
        break;
      default:
        send_info(now);
        break;
    }
  }
}

void Hvac::send_raw(const uint8_t* data, size_t n, uint64_t now) {
  if (uart_.write(data, n) != n) ++counters_.short_writes;
  last_send_ = now;
  ++counters_.packets_tx;
  if (debug_) emit_packet(PacketDir::Tx, data, n, now);
}

void Hvac::send_info(uint64_t now) {
  uint8_t type = static_cast<uint8_t>(cn105::InfoType::Settings);
  bool readback = false;
  bool rotate = false;
  if (need_first_settings_) {
    // type stays Settings
  } else if (txn_.phase == TxnPhase::AwaitReadback) {
    readback = true;
  } else {
    type = static_cast<uint8_t>(kRotation[rot_]);
    rotate = true;
  }
  const auto p = cn105::encode_info_request_raw(type);
  send_raw(p.data(), p.size(), now);
  inflight_ = {Kind::Info, type, readback,
               now + us(timing::kReplyTimeoutMs)};
  if (rotate) rot_ = static_cast<uint8_t>((rot_ + 1) % kRotation.size());
}

}  // namespace e4m::hvac
