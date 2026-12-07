#include "e4m/status_led/derive.hpp"

namespace e4m::status_led {

StateSet derive_states(const Inputs& in) {
  StateSet s = in.external;
  if (in.ota) s = s.with(State::OtaInProgress);
  if (in.reset_armed) s = s.with(State::ResetArmed);
  if (in.setup) s = s.with(State::SetupMode);
  if (in.wifi_expected && !in.sta_up && !in.auth_failed) {
    s = s.with(State::WifiConnecting);
  }
  // "Wi-Fi up" also holds when no station network is expected at all.
  const bool wifi_ok = in.sta_up || !in.wifi_expected;
  if (wifi_ok && !in.hvac_up && !in.fault) s = s.with(State::HvacLinkDown);
  if (in.auth_failed || in.fault) s = s.with(State::Error);
  if (!in.fault && wifi_ok && in.hvac_up &&
      (in.mqtt_up || !in.mqtt_expected)) {
    s = s.with(State::AllUp);
  }
  return s;
}

}  // namespace e4m::status_led
