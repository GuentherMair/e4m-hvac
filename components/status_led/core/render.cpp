#include "e4m/status_led/render.hpp"

#include <algorithm>
#include <cstddef>

#include "e4m/status_led/patterns.hpp"
#include "e4m/status_led/table.hpp"

namespace e4m::status_led {

namespace {

constexpr uint64_t kUsPerMs = 1000;

// Highest-priority state that may show now, or nothing.
std::optional<State> pick(StateSet states, bool led_enabled, uint64_t now_us,
                          uint64_t all_up_since_us) {
  for (uint8_t i = 0; i < kStateCount; ++i) {
    const State s = static_cast<State>(i);
    if (!states.has(s)) continue;
    const bool safety = s == State::OtaInProgress || s == State::ResetArmed;
    if (!led_enabled && !safety) continue;
    if (s == State::AllUp &&
        now_us - all_up_since_us >= table::kAllUpHoldUs) {
      continue;
    }
    return s;
  }
  return std::nullopt;
}

// Time from `phase` to the first boundary after it in `edges`.
uint64_t until_next_edge(uint64_t phase, const uint64_t* edges, int count) {
  for (int i = 0; i < count; ++i) {
    if (edges[i] > phase) return edges[i] - phase;
  }
  return edges[count - 1] - phase;
}

}  // namespace

Rendered render(StateSet states, bool led_enabled, uint64_t now_us,
                uint64_t all_up_since_us) {
  const std::optional<State> chosen =
      pick(states, led_enabled, now_us, all_up_since_us);
  if (!chosen) {
    return Rendered{};
  }

  const State s = *chosen;
  const table::Spec& sp = table::kSpecs[static_cast<size_t>(s)];
  const uint8_t pct = std::min(sp.pct, table::kBrightnessCapPct);
  const uint64_t period = uint64_t{sp.period_ms} * kUsPerMs;
  const uint64_t on = uint64_t{sp.on_ms} * kUsPerMs;
  const uint64_t phase = now_us % period;

  uint8_t level = 255;
  std::optional<uint64_t> next;
  switch (sp.kind) {
    case table::Kind::Solid:
      break;
    case table::Kind::Blink: {
      level = patterns::blink_on(phase, period, on) ? 255 : 0;
      const uint64_t edges[] = {on, period};
      next = now_us + until_next_edge(phase, edges, 2);
      break;
    }
    case table::Kind::DoubleBlink: {
      level = patterns::double_blink_on(phase, period, on) ? 255 : 0;
      const uint64_t edges[] = {on, 2 * on, 3 * on, period};
      next = now_us + until_next_edge(phase, edges, 4);
      break;
    }
    case table::Kind::Pulse:
      level = patterns::pulse_level(phase, period);
      next = now_us + table::kPulseStepUs;
      break;
  }

  if (s == State::AllUp) {
    next = all_up_since_us + table::kAllUpHoldUs;
  }
  return Rendered{patterns::scale(sp.color, pct, level), next};
}

Rendered Led::update(StateSet states, bool led_enabled, uint64_t now_us) {
  if (states.has(State::AllUp) && !prev_.has(State::AllUp)) {
    all_up_since_us_ = now_us;
  }
  prev_ = states;
  return render(states, led_enabled, now_us, all_up_since_us_);
}

}  // namespace e4m::status_led
