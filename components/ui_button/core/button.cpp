#include "e4m/ui_button/button.hpp"

#include "e4m/ui_button/timing.hpp"

namespace e4m::ui_button {

namespace t = timing;

Fired Button::feed(bool pressed, uint64_t now_us) {
  return step(true, pressed, now_us);
}

Fired Button::tick(uint64_t now_us) { return step(false, false, now_us); }

Fired Button::step(bool has_sample, bool pressed, uint64_t now_us) {
  last_us_ = now_us;
  if (has_sample) {
    if (pressed == held_) {
      pending_ = false;
    } else if (!pending_) {
      pending_ = true;
      pending_us_ = now_us;
    }
  }

  const bool mature = pending_ && now_us - pending_us_ >= t::kDebounceUs;
  const bool was_held = held_;
  if (mature && !was_held) {
    held_ = true;
    press_us_ = pending_us_;
    pending_ = false;
    setup_done_ = false;
    reset_done_ = false;
  }

  Fired out;
  fire_due(now_us, out);

  if (mature && was_held) {
    held_ = false;
    pending_ = false;
  }
  return out;
}

// While a release is pending, a hold mark counts only if the release
// started after it (the press was still down at the mark).
void Button::fire_due(uint64_t now_us, Fired& out) {
  if (!held_) {
    return;
  }
  const uint64_t held_for = now_us - press_us_;
  const bool releasing = pending_;
  const uint64_t release_at = pending_us_ - press_us_;
  const auto alive = [&](uint64_t mark) {
    return !releasing || release_at > mark;
  };

  if (!setup_done_ && held_for >= t::kSetupHoldUs &&
      alive(t::kSetupHoldUs)) {
    setup_done_ = true;
    out.setup = true;
  }
  if (!reset_done_ && held_for >= t::kResetHoldUs &&
      alive(t::kResetHoldUs)) {
    reset_done_ = true;
    out.reset = true;
  }
}

std::optional<uint64_t> Button::next_due_us() const {
  std::optional<uint64_t> best;
  const auto consider = [&](uint64_t due) {
    const auto ahead = [&](uint64_t x) {
      return static_cast<int64_t>(x - last_us_);
    };
    if (!best || ahead(due) < ahead(*best)) {
      best = due;
    }
  };

  if (pending_) {
    consider(pending_us_ + t::kDebounceUs);
  }
  if (held_) {
    const uint64_t release_at = pending_ ? pending_us_ - press_us_ : 0;
    const auto open = [&](uint64_t mark) {
      return !pending_ || release_at > mark;
    };
    if (!setup_done_ && open(t::kSetupHoldUs)) {
      consider(press_us_ + t::kSetupHoldUs);
    }
    if (!reset_done_ && open(t::kResetHoldUs)) {
      consider(press_us_ + t::kResetHoldUs);
    }
  }
  return best;
}

}  // namespace e4m::ui_button
