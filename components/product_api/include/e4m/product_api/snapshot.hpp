#pragma once

#include <mutex>

#include "e4m/product_api/ports.hpp"

namespace e4m::api {

// Thread-safe copy of what the heat pump and the sensors report. Writers are
// bus handlers, readers the httpd and the SSE task.
class ProductSnapshot {
 public:
  ProductSnapshot() = default;
  ProductSnapshot(const ProductSnapshot&) = delete;
  ProductSnapshot& operator=(const ProductSnapshot&) = delete;

  ProductState get() const;

  // Keeps the unit's 0.5 C latch (`extended`) across limits reloads.
  void set_limits(const Limits& l, bool display_f);
  // True when the value changed.
  bool set_extended(bool extended);
  void set_hvac_link(bool connected);
  void set_hvac_settings(const HvacSettings& s);
  void set_hvac_status(const HvacStatus& s);
  void set_sensor_present(const SensorPresent& p);
  void set_env_reading(const EnvReading& r);
  void set_env_iaq(bool has_iaq);

 private:
  mutable std::mutex mu_;
  ProductState s_;
  bool extended_ = false;
};

}  // namespace e4m::api
