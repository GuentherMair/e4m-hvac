#pragma once

#include <cstdint>

namespace e4m::ota {

enum class ConfirmAction : uint8_t { None, MarkValid };

// Decides when a pending-verify image may be marked valid: setup mode was
// reached, or (STA or setup AP up) AND HTTP serving AND >= 60 s since arm().
// The glue arms it at start, never from a one-shot event.
// A reset before that rolls back in the bootloader; nothing to do here.
class ConfirmPolicy {
 public:
  static constexpr uint64_t kStableUs = 60'000'000;

  // false when the running image is already valid: tick() stays None.
  explicit ConfirmPolicy(bool pending_verify) : pending_(pending_verify) {}
  // Already armed: the window starts at `armed_at_us` (the glue's start()).
  ConfirmPolicy(bool pending_verify, uint64_t armed_at_us)
      : pending_(pending_verify), armed_(true), armed_at_us_(armed_at_us) {}

  // Starts the stability window. Inputs set earlier count.
  void arm(uint64_t now_us);

  void set_net_up(bool up) { net_up_ = up; }
  void set_ap_up(bool up) { ap_up_ = up; }
  void set_http_serving(bool serving) { http_ = serving; }
  void set_setup_mode(bool active) { setup_reached_ |= active; }

  // Returns MarkValid exactly once, then None.
  ConfirmAction tick(uint64_t now_us);

  // The glue's mark-valid call failed: tick() offers MarkValid again.
  void mark_failed() { confirmed_ = false; }

  bool pending() const { return pending_ && !confirmed_; }

 private:
  bool pending_;
  bool confirmed_ = false;
  bool armed_ = false;
  uint64_t armed_at_us_ = 0;
  bool net_up_ = false;
  bool ap_up_ = false;
  bool http_ = false;
  bool setup_reached_ = false;
};

}  // namespace e4m::ota
