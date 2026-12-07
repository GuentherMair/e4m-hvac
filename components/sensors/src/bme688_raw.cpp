#include "bme688_raw.hpp"

#if defined(E4M_SENSOR_BME688) && !defined(E4M_BSEC2)

#include "esp_log.h"

namespace e4m::sensors {

namespace {

constexpr const char* kTag = "sensors.bme688";
// Slack on top of the datasheet duration; the chip clock is not exact.
constexpr uint64_t kReadySlackUs = 5000;
constexpr uint64_t kRetryUs = 10000;
constexpr uint8_t kMaxRetries = 3;
constexpr uint64_t kFailRetryUs = 1000000;

}  // namespace

bool Bme688Raw::begin(uint64_t now_us) {
  if (!bme68x_open(dev_, link_)) return false;

  conf_ = {};
  conf_.os_temp = BME68X_OS_2X;
  conf_.os_pres = BME68X_OS_16X;
  conf_.os_hum = BME68X_OS_1X;
  conf_.filter = BME68X_FILTER_OFF;
  conf_.odr = BME68X_ODR_NONE;
  heater_ = {};
  heater_.enable = BME68X_ENABLE;
  heater_.heatr_temp = kHeaterC;
  heater_.heatr_dur = kHeaterMs;

  int8_t rc = bme68x_set_conf(&conf_, &dev_);
  if (rc == BME68X_OK) {
    rc = bme68x_set_heatr_conf(BME68X_FORCED_MODE, &heater_, &dev_);
  }
  if (rc != BME68X_OK) {
    ESP_LOGE(kTag, "configuration failed rc=%d", static_cast<int>(rc));
    return false;
  }
  meas_us_ = bme68x_get_meas_dur(BME68X_FORCED_MODE, &conf_, &dev_) +
             uint32_t{kHeaterMs} * 1000;
  phase_ = Phase::Trigger;
  retries_ = 0;
  cycle_us_ = now_us;
  due_us_ = now_us;
  return true;
}

BackendStatus Bme688Raw::run(uint64_t now_us, Bme688Output& out) {
  return phase_ == Phase::Trigger ? trigger(now_us) : fetch(now_us, out);
}

BackendStatus Bme688Raw::trigger(uint64_t now_us) {
  const int8_t rc = bme68x_set_op_mode(BME68X_FORCED_MODE, &dev_);
  if (rc != BME68X_OK) {
    ESP_LOGW(kTag, "trigger failed rc=%d", static_cast<int>(rc));
    due_us_ = now_us + kFailRetryUs;
    return BackendStatus::Failed;
  }
  phase_ = Phase::Fetch;
  retries_ = 0;
  due_us_ = now_us + meas_us_ + kReadySlackUs;
  return BackendStatus::NoData;
}

// Cycles stay anchored to the first trigger; a stall re-anchors, no burst.
void Bme688Raw::schedule_next(uint64_t now_us) {
  phase_ = Phase::Trigger;
  cycle_us_ += kPeriodUs;
  if (cycle_us_ <= now_us) cycle_us_ = now_us + kPeriodUs;
  due_us_ = cycle_us_;
}

BackendStatus Bme688Raw::fetch(uint64_t now_us, Bme688Output& out) {
  bme68x_data data = {};
  uint8_t n = 0;
  const int8_t rc = bme68x_get_data(BME68X_FORCED_MODE, &data, &n, &dev_);
  if (rc < 0) {
    ESP_LOGW(kTag, "read failed rc=%d", static_cast<int>(rc));
    schedule_next(now_us);
    return BackendStatus::Failed;
  }
  if (n == 0) {
    // Not finished yet: look again shortly, then give the cycle up.
    if (++retries_ <= kMaxRetries) {
      due_us_ = now_us + kRetryUs;
      return BackendStatus::NoData;
    }
    ESP_LOGW(kTag, "no new data after the measurement time");
    schedule_next(now_us);
    return BackendStatus::Failed;
  }
  out.t_raw_c = data.temperature;
  out.rh_raw_pct = data.humidity;
  out.p_pa = data.pressure;
  constexpr uint8_t kGasOk = BME68X_GASM_VALID_MSK | BME68X_HEAT_STAB_MSK;
  if ((data.status & kGasOk) == kGasOk) out.gas_ohm = data.gas_resistance;
  schedule_next(now_us);
  return BackendStatus::Sample;
}

}  // namespace e4m::sensors

#endif
