#pragma once

#include <cstdint>
#include <mutex>
#include <string_view>

#include "e4m/api/product_ports.hpp"
#include "e4m/events.hpp"

namespace e4m::api {

// Thread-safe copy of the device state. Writers are the bus handlers of the
// api glue; readers are the httpd task (GET /api/state) and the SSE task.
// Every method holds the mutex only for a struct copy.
class Snapshot {
 public:
  Snapshot() = default;
  Snapshot(const Snapshot&) = delete;
  Snapshot& operator=(const Snapshot&) = delete;

  void init(std::string_view fw, const Limits& limits);

  StateSnapshot get() const;
  uint8_t ota_percent() const;

  // Keeps the unit's 0.5 C latch (`extended`) across limits reloads.
  void set_limits(const Limits& l);
  // True when the value changed.
  bool set_extended(bool extended);
  void set_display_f(bool display_f);
  void set_tz(const units::TzRule& tz);
  void set_clock_12h(bool clock_12h);
  void set_hvac_link(bool connected);
  void set_hvac_settings(const HvacSettings& s);
  void set_hvac_status(const HvacStatus& s);
  void set_sensor_present(const SensorPresent& p);
  void set_env_reading(const EnvReading& r);
  void set_env_iaq(bool has_iaq);
  void set_sta_up(uint32_t ip4, int8_t rssi);
  void set_sta_down();
  void set_rssi(int8_t rssi);
  void set_ap(bool up);
  void set_mqtt(bool connected);
  void set_setup(bool active);
  void set_ota(OtaState state, uint8_t percent);

 private:
  mutable std::mutex mu_;
  StateSnapshot s_;
  bool extended_ = false;
  uint8_t ota_percent_ = 0;
};

}  // namespace e4m::api
