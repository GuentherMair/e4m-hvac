#include <algorithm>

#include "e4m/cn105/encode.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/hvac/hvac.hpp"

namespace e4m::hvac {

namespace {

constexpr uint64_t us(uint32_t ms) { return uint64_t{ms} * timing::kUsPerMs; }

}  // namespace

void Hvac::submit(const RemoteTempCmd& cmd) {
  // Refused here, so it neither replaces a pending value nor feeds the
  // timeout. Written so that NaN fails too.
  if (!cmd.clear && !(cmd.value_c >= kRemoteTempMinC &&
                      cmd.value_c <= kRemoteTempMaxC)) {
    ++counters_.remote_ignored;
    return;
  }
  // Applied by the next tick(), which knows the time. Latest wins.
  inbox_.pending = true;
  inbox_.clear = cmd.clear;
  inbox_.value = cmd.value_c;
}

void Hvac::set_remote_timeout_s(uint32_t seconds) {
  remote_timeout_s_ = std::max<uint32_t>(seconds, 1);
}

void Hvac::apply_remote_inbox(uint64_t now) {
  if (!inbox_.pending) return;
  inbox_.pending = false;
  const bool was_active = remote_value_.has_value();

  if (inbox_.clear) {
    remote_value_.reset();
    remote_dirty_ = false;
    if (remote_unit_on_) remote_disable_ = true;
  } else {
    const auto q = cn105::quantize_remote_temp(inbox_.value);
    if (!q) return;  // NaN only, which submit() refuses
    if (!was_active || *q != *remote_value_) remote_dirty_ = true;
    remote_value_ = q;
    remote_deadline_ = now + uint64_t{remote_timeout_s_} * 1000000u;
    remote_disable_ = false;
  }
  if (was_active != remote_value_.has_value()) {
    status_.remote_active = remote_value_.has_value();
    note_status(now, false);
  }
}

void Hvac::remote_housekeeping(uint64_t now) {
  if (!remote_value_ || now < remote_deadline_) return;
  remote_value_.reset();
  remote_dirty_ = false;
  if (remote_unit_on_) remote_disable_ = true;
  status_.remote_active = false;
  note_status(now, false);
}

std::optional<uint64_t> Hvac::remote_due() const {
  if (remote_disable_) return 0;
  if (!remote_value_) return std::nullopt;
  if (remote_dirty_) {
    return remote_sent_once_ ? remote_tx_at_ + us(timing::kRemoteChangeMinMs)
                             : 0;
  }
  return remote_tx_at_ + us(timing::kRemoteRefreshMs);
}

void Hvac::send_remote(uint64_t now) {
  cn105::Packet22 pkt;
  if (remote_disable_) {
    pkt = cn105::encode_remote_temp(std::nullopt);
    remote_disable_ = false;
    remote_unit_on_ = false;
  } else if (remote_value_) {
    pkt = cn105::encode_remote_temp(*remote_value_);
    remote_unit_on_ = true;
    remote_dirty_ = false;
  } else {
    return;
  }
  remote_tx_at_ = now;
  remote_sent_once_ = true;
  send_raw(pkt.data(), pkt.size(), now);
  inflight_ = {Kind::Remote, 0, false, now + us(timing::kReplyTimeoutMs)};
}

}  // namespace e4m::hvac
