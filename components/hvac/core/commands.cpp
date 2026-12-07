#include <algorithm>

#include "e4m/cn105/encode.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/hvac/validate.hpp"

namespace e4m::hvac {

namespace {

constexpr uint64_t us(uint32_t ms) { return uint64_t{ms} * timing::kUsPerMs; }

// Latest wins, field by field.
void merge(SettingsPatch& dst, const SettingsPatch& src) {
  if (src.power) dst.power = src.power;
  if (src.mode) dst.mode = src.mode;
  if (src.setpoint_c) dst.setpoint_c = src.setpoint_c;
  if (src.fan) dst.fan = src.fan;
  if (src.vane) dst.vane = src.vane;
  if (src.wide_vane) dst.wide_vane = src.wide_vane;
}

// The wanted value when the reply does not show it; nullopt when it does.
template <typename T>
std::optional<T> unmet(const std::optional<T>& wanted,
                       const std::optional<T>& got) {
  if (wanted && !(got && *got == *wanted)) return wanted;
  return std::nullopt;
}

}  // namespace

void Hvac::submit(const HvacSetCmd& cmd) {
  const VetResult v = vet_patch(cmd.patch, limits_, extended_);
  if (v.reject) {
    report(cmd.cmd_id, CmdResult::Rejected, *v.reject);
    return;
  }
  if (state_ != State::Connected) {
    report(cmd.cmd_id, CmdResult::Failed, CmdReason::Link);
    return;
  }
  if (qn_ >= queue_.size()) {
    ++counters_.queue_overflows;
    report(cmd.cmd_id, CmdResult::Failed, CmdReason::Timeout);
    return;
  }
  // Kept raw: it is vetted again when merged, after any latch change.
  queue_[qn_++] = {cmd.cmd_id, cmd.patch};
}

void Hvac::report(uint32_t id, CmdResult result, CmdReason reason) {
  sink_.cmd_result(HvacCmdResult{id, result, reason});
}

void Hvac::build_txn() {
  Txn t;
  for (size_t i = 0; i < qn_; ++i) {
    const VetResult v = vet_patch(queue_[i].patch, limits_, extended_);
    if (v.reject) {
      report(queue_[i].id, CmdResult::Rejected, *v.reject);
      continue;
    }
    merge(t.patch, v.patch);
    t.ids[t.n_ids++] = queue_[i].id;
  }
  qn_ = 0;
  if (t.n_ids == 0) return;
  t.phase = TxnPhase::Ready;
  txn_ = t;
}

void Hvac::send_set(uint64_t now) {
  if (txn_.phase == TxnPhase::Idle) {
    build_txn();
    if (txn_.phase == TxnPhase::Idle) return;
  }
  const cn105::SetContext ctx{extended_, wide_vane_adj_};
  const auto pkt = cn105::encode_set(txn_.patch, ctx);
  if (!pkt) {
    complete_txn(CmdResult::Failed, CmdReason::Invalid);
    return;
  }
  send_raw(pkt->data(), pkt->size(), now);
  ++txn_.sends;
  txn_.phase = TxnPhase::AwaitAck;
  inflight_ = {Kind::Set, 0, false, now + us(timing::kReplyTimeoutMs)};
}

void Hvac::verify_readback(const cn105::SettingsReply& r) {
  const SettingsPatch& want = txn_.patch;
  SettingsPatch rest;
  rest.power = unmet(want.power, r.power);
  rest.mode = unmet(want.mode, r.mode);
  rest.fan = unmet(want.fan, r.fan);
  rest.vane = unmet(want.vane, r.vane);
  rest.wide_vane = unmet(want.wide_vane, r.wide_vane);
  if (want.setpoint_c) {
    // Compare what the encoder sent, not what the caller asked for.
    const auto sent = cn105::quantize_setpoint(*want.setpoint_c, extended_);
    if (!(sent && r.setpoint_c && *r.setpoint_c == *sent)) {
      rest.setpoint_c = want.setpoint_c;
    }
  }

  if (rest.empty()) {
    complete_txn(CmdResult::Applied, CmdReason::None);
  } else if (txn_.resends >= timing::kMismatchResends) {
    complete_txn(CmdResult::Failed, CmdReason::Mismatch);
  } else {
    ++counters_.mismatch_resends;
    ++txn_.resends;
    txn_.sends = 0;
    txn_.patch = rest;
    txn_.phase = TxnPhase::Ready;
  }
}

void Hvac::complete_txn(CmdResult result, CmdReason reason) {
  const Txn t = txn_;
  txn_ = Txn{};
  for (size_t i = 0; i < t.n_ids; ++i) report(t.ids[i], result, reason);
}

void Hvac::fail_all(CmdResult result, CmdReason reason) {
  complete_txn(result, reason);
  const size_t n = qn_;
  qn_ = 0;
  for (size_t i = 0; i < n; ++i) report(queue_[i].id, result, reason);
}

}  // namespace e4m::hvac
