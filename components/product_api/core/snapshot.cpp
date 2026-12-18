#include "e4m/product_api/snapshot.hpp"

namespace e4m::api {
namespace {

void refresh_stale(HvacSnapshot& h) {
  h.stale = !h.link && (h.have_settings || h.have_status);
}

}  // namespace

ProductState ProductSnapshot::get() const {
  std::lock_guard<std::mutex> g(mu_);
  return s_;
}

void ProductSnapshot::set_limits(const Limits& l, bool display_f) {
  std::lock_guard<std::mutex> g(mu_);
  s_.limits = l;
  s_.limits.extended = extended_;
  s_.display_f = display_f;
}

bool ProductSnapshot::set_extended(bool extended) {
  std::lock_guard<std::mutex> g(mu_);
  const bool changed = extended_ != extended;
  extended_ = extended;
  s_.limits.extended = extended;
  return changed;
}

void ProductSnapshot::set_hvac_link(bool connected) {
  std::lock_guard<std::mutex> g(mu_);
  s_.hvac.link = connected;
  refresh_stale(s_.hvac);
}

void ProductSnapshot::set_hvac_settings(const HvacSettings& s) {
  std::lock_guard<std::mutex> g(mu_);
  s_.hvac.settings = s;
  s_.hvac.have_settings = true;
  refresh_stale(s_.hvac);
}

void ProductSnapshot::set_hvac_status(const HvacStatus& s) {
  std::lock_guard<std::mutex> g(mu_);
  s_.hvac.status = s;
  s_.hvac.have_status = true;
  refresh_stale(s_.hvac);
}

void ProductSnapshot::set_sensor_present(const SensorPresent& p) {
  std::lock_guard<std::mutex> g(mu_);
  s_.env.present = p.present;
  s_.env.kind = p.present ? p.kind : SensorKind::None;
  if (!p.present) s_.env.have_reading = false;
}

void ProductSnapshot::set_env_iaq(bool has_iaq) {
  std::lock_guard<std::mutex> g(mu_);
  s_.env.has_iaq = has_iaq;
}

void ProductSnapshot::set_env_reading(const EnvReading& r) {
  std::lock_guard<std::mutex> g(mu_);
  s_.env.present = true;
  s_.env.reading = r;
  s_.env.have_reading = true;
}

}  // namespace e4m::api
