#include "e4m/api/snapshot.hpp"

namespace e4m::api {
namespace {

void refresh_stale(HvacSnapshot& h) {
  h.stale = !h.link && (h.have_settings || h.have_status);
}

}  // namespace

void Snapshot::init(std::string_view fw, const Limits& limits) {
  std::lock_guard<std::mutex> g(mu_);
  s_.sys.fw = fw;
  s_.limits = limits;
  s_.limits.extended = extended_;
}

StateSnapshot Snapshot::get() const {
  std::lock_guard<std::mutex> g(mu_);
  return s_;
}

uint8_t Snapshot::ota_percent() const {
  std::lock_guard<std::mutex> g(mu_);
  return ota_percent_;
}

void Snapshot::set_limits(const Limits& l) {
  std::lock_guard<std::mutex> g(mu_);
  s_.limits = l;
  s_.limits.extended = extended_;
}

bool Snapshot::set_extended(bool extended) {
  std::lock_guard<std::mutex> g(mu_);
  const bool changed = extended_ != extended;
  extended_ = extended;
  s_.limits.extended = extended;
  return changed;
}

void Snapshot::set_display_f(bool display_f) {
  std::lock_guard<std::mutex> g(mu_);
  s_.display_f = display_f;
}

void Snapshot::set_tz(const units::TzRule& tz) {
  std::lock_guard<std::mutex> g(mu_);
  s_.tz = tz;
}

void Snapshot::set_clock_12h(bool clock_12h) {
  std::lock_guard<std::mutex> g(mu_);
  s_.sys.clock_12h = clock_12h;
}

void Snapshot::set_hvac_link(bool connected) {
  std::lock_guard<std::mutex> g(mu_);
  s_.hvac.link = connected;
  refresh_stale(s_.hvac);
}

void Snapshot::set_hvac_settings(const HvacSettings& s) {
  std::lock_guard<std::mutex> g(mu_);
  s_.hvac.settings = s;
  s_.hvac.have_settings = true;
  refresh_stale(s_.hvac);
}

void Snapshot::set_hvac_status(const HvacStatus& s) {
  std::lock_guard<std::mutex> g(mu_);
  s_.hvac.status = s;
  s_.hvac.have_status = true;
  refresh_stale(s_.hvac);
}

void Snapshot::set_sensor_present(const SensorPresent& p) {
  std::lock_guard<std::mutex> g(mu_);
  s_.env.present = p.present;
  s_.env.kind = p.present ? p.kind : SensorKind::None;
  if (!p.present) s_.env.have_reading = false;
}

void Snapshot::set_env_iaq(bool has_iaq) {
  std::lock_guard<std::mutex> g(mu_);
  s_.env.has_iaq = has_iaq;
}

void Snapshot::set_env_reading(const EnvReading& r) {
  std::lock_guard<std::mutex> g(mu_);
  s_.env.present = true;
  s_.env.reading = r;
  s_.env.have_reading = true;
}

void Snapshot::set_sta_up(uint32_t ip4, int8_t rssi) {
  std::lock_guard<std::mutex> g(mu_);
  s_.net.sta_up = true;
  s_.net.ip4 = ip4;
  s_.net.rssi = rssi;
}

void Snapshot::set_sta_down() {
  std::lock_guard<std::mutex> g(mu_);
  s_.net.sta_up = false;
  s_.net.ip4 = 0;
  s_.net.rssi = 0;
}

void Snapshot::set_rssi(int8_t rssi) {
  std::lock_guard<std::mutex> g(mu_);
  if (s_.net.sta_up) s_.net.rssi = rssi;
}

void Snapshot::set_ap(bool up) {
  std::lock_guard<std::mutex> g(mu_);
  s_.net.ap = up;
}

void Snapshot::set_mqtt(bool connected) {
  std::lock_guard<std::mutex> g(mu_);
  s_.net.mqtt = connected;
}

void Snapshot::set_setup(bool active) {
  std::lock_guard<std::mutex> g(mu_);
  s_.sys.setup = active;
}

void Snapshot::set_ota(OtaState state, uint8_t percent) {
  std::lock_guard<std::mutex> g(mu_);
  s_.sys.ota = state;
  ota_percent_ = percent;
}

}  // namespace e4m::api
