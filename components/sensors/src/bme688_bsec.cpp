#include "bme688_bsec.hpp"

#ifdef E4M_BSEC2

#include <algorithm>
#include <cstring>

#include "esp_log.h"

namespace e4m::sensors {

namespace {

// The selected BSEC config (cmake: E4M_BSEC_CONFIG): 4-byte LE size + blob.
constexpr uint8_t kConfigFile[] = {
#include "bsec_config_blob.inc"
};

constexpr const char* kTag = "sensors.bsec";

constexpr float kSampleRate = BSEC_SAMPLE_RATE_LP;
// Heater time plus measurement time of one parallel-mode step.
constexpr int kParallelStepMs = 140;
constexpr int64_t kStepNs = int64_t{kParallelStepMs} * 1000000;
constexpr uint64_t kReadySlackUs = 5000;
constexpr uint64_t kMinCallGapUs = 1000;
constexpr uint64_t kFailRetryUs = 1000000;
constexpr size_t kConfigHeaderBytes = 4;

constexpr std::array<uint8_t, 11> kOutputs{{
    BSEC_OUTPUT_IAQ,
    BSEC_OUTPUT_STATIC_IAQ,
    BSEC_OUTPUT_CO2_EQUIVALENT,
    BSEC_OUTPUT_BREATH_VOC_EQUIVALENT,
    BSEC_OUTPUT_GAS_PERCENTAGE,
    BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE,
    BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY,
    BSEC_OUTPUT_RAW_TEMPERATURE,
    BSEC_OUTPUT_RAW_HUMIDITY,
    BSEC_OUTPUT_RAW_PRESSURE,
    BSEC_OUTPUT_RAW_GAS,
}};

int64_t to_ns(uint64_t us) { return static_cast<int64_t>(us) * 1000; }

void collect(const bsec_output_t* o, uint8_t n, Bme688Output& out,
             uint8_t& accuracy) {
  for (uint8_t i = 0; i < n; ++i) {
    switch (o[i].sensor_id) {
      case BSEC_OUTPUT_IAQ:
        out.iaq = o[i].signal;
        out.iaq_accuracy = accuracy = o[i].accuracy;
        break;
      case BSEC_OUTPUT_STATIC_IAQ: out.static_iaq = o[i].signal; break;
      case BSEC_OUTPUT_CO2_EQUIVALENT: out.co2eq_ppm = o[i].signal; break;
      case BSEC_OUTPUT_BREATH_VOC_EQUIVALENT:
        out.bvoc_ppm = o[i].signal;
        break;
      case BSEC_OUTPUT_GAS_PERCENTAGE: out.gas_pct = o[i].signal; break;
      case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE:
        out.t_comp_c = o[i].signal;
        break;
      case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY:
        out.rh_comp_pct = o[i].signal;
        break;
      case BSEC_OUTPUT_RAW_TEMPERATURE: out.t_raw_c = o[i].signal; break;
      case BSEC_OUTPUT_RAW_HUMIDITY: out.rh_raw_pct = o[i].signal; break;
      case BSEC_OUTPUT_RAW_PRESSURE: out.p_pa = o[i].signal; break;
      case BSEC_OUTPUT_RAW_GAS: out.gas_ohm = o[i].signal; break;
      default: break;
    }
  }
}

}  // namespace

// ---- start-up --------------------------------------------------------------

bool Bme688Bsec::begin(uint64_t now_us) {
  // A re-probe restarts BSEC from the stored state: store the fresh one first.
  if (begun_ && policy_.allowed(accuracy_)) save_state(now_us);
  begun_ = false;
  if (!bme68x_open(dev_, link_)) return false;
  mode_ = Mode::Sleep;
  conf_ = {};
  heater_ = {};

  if (!version_logged_) {
    bsec_version_t v = {};
    if (bsec_get_version(&v) == BSEC_OK) {
      ESP_LOGI(kTag, "BSEC %u.%u.%u.%u", v.major, v.minor, v.major_bugfix,
               v.minor_bugfix);
    }
    version_logged_ = true;
  }
  if (!init_library(true)) return false;

  policy_.reset(now_us);
  accuracy_ = 0xFF;
  phase_ = Phase::Control;
  next_call_us_ = 0;
  due_us_ = now_us;
  begun_ = true;
  return true;
}

bool Bme688Bsec::init_library(bool restore) {
  constexpr size_t total = sizeof kConfigFile;
  const uint8_t* cfg = kConfigFile;
  const size_t blob =
      total > kConfigHeaderBytes
          ? static_cast<size_t>(cfg[0]) | static_cast<size_t>(cfg[1]) << 8 |
                static_cast<size_t>(cfg[2]) << 16 |
                static_cast<size_t>(cfg[3]) << 24
          : 0;
  if (blob == 0 || blob != total - kConfigHeaderBytes ||
      blob > BSEC_MAX_PROPERTY_BLOB_SIZE) {
    ESP_LOGE(kTag, "embedded config blob is malformed (%u of %u bytes)",
             static_cast<unsigned>(blob), static_cast<unsigned>(total));
    return false;
  }

  for (int attempt = 0; attempt < 2; ++attempt) {
    bsec_library_return_t rc = bsec_init();
    if (rc != BSEC_OK) {
      ESP_LOGE(kTag, "bsec_init rc=%d", static_cast<int>(rc));
      return false;
    }
    rc = bsec_set_configuration(cfg + kConfigHeaderBytes,
                                static_cast<uint32_t>(blob), work_.data(),
                                static_cast<uint32_t>(work_.size()));
    if (rc != BSEC_OK) {
      ESP_LOGE(kTag, "bsec_set_configuration rc=%d", static_cast<int>(rc));
      return false;
    }
    if (!restore) break;

    std::array<uint8_t, BSEC_MAX_STATE_BLOB_SIZE> state;
    const size_t n = store_.load(state.data(), state.size());
    if (n == 0) {
      ESP_LOGI(kTag, "no saved state, starting fresh");
      break;
    }
    rc = bsec_set_state(state.data(), static_cast<uint32_t>(n), work_.data(),
                        static_cast<uint32_t>(work_.size()));
    if (rc >= BSEC_OK) {
      ESP_LOGI(kTag, "state restored (%u B)", static_cast<unsigned>(n));
      break;
    }
    // A failed restore may leave BSEC half-loaded: reinitialise cleanly.
    ESP_LOGW(kTag, "saved state rejected rc=%d, discarding",
             static_cast<int>(rc));
    store_.erase();
    restore = false;
  }
  return subscribe();
}

bool Bme688Bsec::subscribe() {
  std::array<bsec_sensor_configuration_t, kOutputs.size()> req;
  for (size_t i = 0; i < kOutputs.size(); ++i) {
    req[i].sensor_id = kOutputs[i];
    req[i].sample_rate = kSampleRate;
  }
  std::array<bsec_sensor_configuration_t, BSEC_MAX_PHYSICAL_SENSOR> need;
  uint8_t n_need = BSEC_MAX_PHYSICAL_SENSOR;
  const bsec_library_return_t rc = bsec_update_subscription(
      req.data(), static_cast<uint8_t>(req.size()), need.data(), &n_need);
  if (rc < BSEC_OK) {
    ESP_LOGE(kTag, "bsec_update_subscription rc=%d", static_cast<int>(rc));
    return false;
  }
  if (rc != BSEC_OK) {
    ESP_LOGW(kTag, "bsec_update_subscription warning %d",
             static_cast<int>(rc));
  }
  return true;
}

// ---- cycle -----------------------------------------------------------------

BackendStatus Bme688Bsec::run(uint64_t now_us, Bme688Output& out) {
  if (!begun_) return BackendStatus::Failed;
  const BackendStatus s = phase_ == Phase::Measuring
                              ? finish_forced(now_us, out)
                              : control(now_us, out);
  if (policy_.due(now_us, accuracy_)) save_state(now_us);
  return s;
}

BackendStatus Bme688Bsec::control(uint64_t now_us, Bme688Output& out) {
  const int64_t ts = to_ns(now_us);
  bsec_bme_settings_t& st = st_;
  st = {};
  const bsec_library_return_t rc = bsec_sensor_control(ts, &st);
  if (rc < BSEC_OK) {
    ESP_LOGW(kTag, "bsec_sensor_control rc=%d", static_cast<int>(rc));
    due_us_ = now_us + kFailRetryUs;
    return BackendStatus::Failed;
  }
  if (rc != BSEC_OK) {
    ESP_LOGD(kTag, "bsec_sensor_control warning %d", static_cast<int>(rc));
  }
  next_call_us_ = st.next_call > 0 ? static_cast<uint64_t>(st.next_call) / 1000
                                   : now_us + kMinCallGapUs;
  due_us_ = std::max(next_call_us_, now_us + kMinCallGapUs);

  switch (st.op_mode) {
    case BME68X_FORCED_MODE:
      if (!st.trigger_measurement) return BackendStatus::NoData;
      if (!apply_forced(now_us)) return BackendStatus::Failed;
      trigger_ns_ = ts;
      process_ = st.process_data;
      phase_ = Phase::Measuring;
      due_us_ = ready_us_;
      return BackendStatus::NoData;
    case BME68X_PARALLEL_MODE:
      if (mode_ != Mode::Parallel && !apply_parallel()) {
        return BackendStatus::Failed;
      }
      if (!st.trigger_measurement) return BackendStatus::NoData;
      return read_and_process(ts, st.process_data, BME68X_PARALLEL_MODE, out);
    default:
      put_asleep();
      return BackendStatus::NoData;
  }
}

BackendStatus Bme688Bsec::finish_forced(uint64_t now_us, Bme688Output& out) {
  phase_ = Phase::Control;
  due_us_ = std::max(next_call_us_, now_us + kMinCallGapUs);
  mode_ = Mode::Sleep;  // the chip falls asleep by itself after a forced run
  return read_and_process(trigger_ns_, process_, BME68X_FORCED_MODE, out);
}

BackendStatus Bme688Bsec::read_and_process(int64_t ts_ns, uint32_t process,
                                           uint8_t mode, Bme688Output& out) {
  std::array<bme68x_data, 3> data{};
  uint8_t n = 0;
  const int8_t rc = bme68x_get_data(mode, data.data(), &n, &dev_);
  if (rc < 0) {
    ESP_LOGW(kTag, "bme68x_get_data rc=%d", static_cast<int>(rc));
    return BackendStatus::Failed;
  }
  bool produced = false;
  n = std::min<uint8_t>(n, static_cast<uint8_t>(data.size()));
  for (uint8_t i = 0; i < n; ++i) {
    if (!(data[i].status & BME68X_NEW_DATA_MSK)) continue;
    // Several fields mean we were late: older ones get older timestamps.
    const int64_t ts = ts_ns - int64_t{n - 1 - i} * kStepNs;
    produced |= feed(ts, process, data[i], mode, out);
  }
  return produced ? BackendStatus::Sample : BackendStatus::NoData;
}

bool Bme688Bsec::feed(int64_t ts_ns, uint32_t process, const bme68x_data& d,
                      uint8_t mode, Bme688Output& out) {
  std::array<bsec_input_t, BSEC_MAX_PHYSICAL_SENSOR> in{};
  uint8_t n = 0;
  const auto add = [&](uint8_t id, float v) {
    in[n++] = bsec_input_t{ts_ns, v, 1, id};
  };
  const bool gas_ok = (d.status & BME68X_GASM_VALID_MSK) != 0;
  if (process & BSEC_PROCESS_TEMPERATURE) {
    add(BSEC_INPUT_TEMPERATURE, d.temperature);
    add(BSEC_INPUT_HEATSOURCE, 0.0f);
  }
  if (process & BSEC_PROCESS_HUMIDITY) add(BSEC_INPUT_HUMIDITY, d.humidity);
  if (process & BSEC_PROCESS_PRESSURE) add(BSEC_INPUT_PRESSURE, d.pressure);
  if ((process & BSEC_PROCESS_GAS) && gas_ok) {
    add(BSEC_INPUT_GASRESISTOR, d.gas_resistance);
  }
  if ((process & BSEC_PROCESS_PROFILE_PART) && gas_ok) {
    add(BSEC_INPUT_PROFILE_PART,
        mode == BME68X_FORCED_MODE ? 0.0f : static_cast<float>(d.gas_index));
  }
  if (n == 0) return false;

  std::array<bsec_output_t, BSEC_NUMBER_OUTPUTS> outs{};
  uint8_t n_out = BSEC_NUMBER_OUTPUTS;
  const bsec_library_return_t rc =
      bsec_do_steps(in.data(), n, outs.data(), &n_out);
  if (rc < BSEC_OK) {
    ESP_LOGW(kTag, "bsec_do_steps rc=%d", static_cast<int>(rc));
    return false;
  }
  if (rc != BSEC_OK) {
    ESP_LOGD(kTag, "bsec_do_steps warning %d", static_cast<int>(rc));
  }
  if (n_out == 0) return false;
  collect(outs.data(), n_out, out, accuracy_);
  return true;
}

// ---- sensor configuration --------------------------------------------------

bool Bme688Bsec::apply_forced(uint64_t now_us) {
  conf_ = {};
  conf_.os_temp = st_.temperature_oversampling;
  conf_.os_pres = st_.pressure_oversampling;
  conf_.os_hum = st_.humidity_oversampling;
  conf_.filter = BME68X_FILTER_OFF;
  conf_.odr = BME68X_ODR_NONE;
  heater_ = {};
  heater_.enable = st_.run_gas ? BME68X_ENABLE : BME68X_DISABLE;
  heater_.heatr_temp = st_.heater_temperature;
  heater_.heatr_dur = st_.heater_duration;

  int8_t rc = bme68x_set_conf(&conf_, &dev_);
  if (rc == BME68X_OK) {
    rc = bme68x_set_heatr_conf(BME68X_FORCED_MODE, &heater_, &dev_);
  }
  if (rc == BME68X_OK) rc = bme68x_set_op_mode(BME68X_FORCED_MODE, &dev_);
  if (rc != BME68X_OK) {
    ESP_LOGW(kTag, "forced setup rc=%d", static_cast<int>(rc));
    due_us_ = now_us + kFailRetryUs;
    return false;
  }
  mode_ = Mode::Forced;
  const uint32_t meas_us =
      bme68x_get_meas_dur(BME68X_FORCED_MODE, &conf_, &dev_) +
      (st_.run_gas ? uint32_t{st_.heater_duration} * 1000 : 0);
  ready_us_ = now_us + meas_us + kReadySlackUs;
  return true;
}

bool Bme688Bsec::apply_parallel() {
  conf_ = {};
  conf_.os_temp = st_.temperature_oversampling;
  conf_.os_pres = st_.pressure_oversampling;
  conf_.os_hum = st_.humidity_oversampling;
  conf_.filter = BME68X_FILTER_OFF;
  conf_.odr = BME68X_ODR_NONE;
  const int meas_ms = static_cast<int>(
      bme68x_get_meas_dur(BME68X_PARALLEL_MODE, &conf_, &dev_) / 1000);
  heater_ = {};
  heater_.enable = st_.run_gas ? BME68X_ENABLE : BME68X_DISABLE;
  heater_.heatr_temp_prof = st_.heater_temperature_profile;
  heater_.heatr_dur_prof = st_.heater_duration_profile;
  heater_.profile_len = st_.heater_profile_len;
  heater_.shared_heatr_dur =
      static_cast<uint16_t>(std::max(1, kParallelStepMs - meas_ms));

  int8_t rc = bme68x_set_conf(&conf_, &dev_);
  if (rc == BME68X_OK) {
    rc = bme68x_set_heatr_conf(BME68X_PARALLEL_MODE, &heater_, &dev_);
  }
  if (rc == BME68X_OK) rc = bme68x_set_op_mode(BME68X_PARALLEL_MODE, &dev_);
  if (rc != BME68X_OK) {
    ESP_LOGW(kTag, "parallel setup rc=%d", static_cast<int>(rc));
    return false;
  }
  mode_ = Mode::Parallel;
  return true;
}

void Bme688Bsec::put_asleep() {
  if (mode_ == Mode::Sleep) return;
  const int8_t rc = bme68x_set_op_mode(BME68X_SLEEP_MODE, &dev_);
  if (rc != BME68X_OK) {
    ESP_LOGW(kTag, "sleep rc=%d", static_cast<int>(rc));
    return;
  }
  mode_ = Mode::Sleep;
}

// ---- state persistence -----------------------------------------------------

void Bme688Bsec::save_state(uint64_t now_us) {
  std::array<uint8_t, BSEC_MAX_STATE_BLOB_SIZE> blob;
  uint32_t n = 0;
  const bsec_library_return_t rc =
      bsec_get_state(0, blob.data(), static_cast<uint32_t>(blob.size()),
                     work_.data(), static_cast<uint32_t>(work_.size()), &n);
  // The next attempt waits a full period either way.
  policy_.saved(now_us);
  if (rc < BSEC_OK || n == 0 || n > blob.size()) {
    ESP_LOGW(kTag, "bsec_get_state rc=%d n=%u", static_cast<int>(rc),
             static_cast<unsigned>(n));
    return;
  }
  if (store_.save(blob.data(), n)) {
    ESP_LOGI(kTag, "state saved (%u B, IAQ accuracy %u)",
             static_cast<unsigned>(n), static_cast<unsigned>(accuracy_));
  }
}

void Bme688Bsec::save_state_now(uint64_t now_us) {
  if (!begun_ || !policy_.allowed(accuracy_)) {
    ESP_LOGI(kTag, "state not saved (BSEC idle or IAQ accuracy %u)",
             static_cast<unsigned>(accuracy_));
    return;
  }
  save_state(now_us);
}

}  // namespace e4m::sensors

#endif
