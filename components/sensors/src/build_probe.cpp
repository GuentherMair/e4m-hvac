#include "e4m/sensors/config.hpp"
#include "e4m/sensors/probe.hpp"

#include "esp_log.h"

#ifdef E4M_SENSOR_BME688
extern "C" {
#include "bme68x.h"
}
#endif
#ifdef E4M_BSEC2
extern "C" {
#include "bsec_interface.h"
}
#endif

namespace e4m::sensors {

namespace {
[[maybe_unused]] const char* const kTag = "sensors";
}

void log_build_probe() {
#if defined(E4M_SENSOR_ENV4)
  ESP_LOGI(kTag, "build: ENV IV (SHT40 + BMP280), no Bosch libraries");
#else
  // A null device is rejected before any I/O, so this is a safe link check.
  const int8_t rc = bme68x_init(nullptr);
  ESP_LOGI(kTag, "build: BME688, SensorAPI linked (bme68x_init(NULL)=%d)",
           static_cast<int>(rc));
#endif
#ifdef E4M_BSEC2
  // No bsec_init() here: BSEC is single-threaded and owned by the sensors task.
  bsec_version_t v = {};
  const bsec_library_return_t rv = bsec_get_version(&v);
  ESP_LOGI(kTag, "build: BSEC2 %u.%u.%u.%u (rc=%d)", v.major, v.minor,
           v.major_bugfix, v.minor_bugfix, static_cast<int>(rv));
#else
  ESP_LOGI(kTag, "build: BSEC2 not linked");
#endif
}

}  // namespace e4m::sensors
