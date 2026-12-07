#pragma once

#include "e4m/sensors/config.hpp"

#ifdef E4M_BSEC2

#include <array>
#include <cstdint>

#include "bme68x_io.hpp"
#include "bsec_interface.h"
#include "bsec_state_store.hpp"
#include "e4m/sensors/bme688.hpp"
#include "e4m/sensors/state_policy.hpp"

namespace e4m::sensors {

// BME688 under BSEC2 at the low-power rate (3 s). BSEC picks mode and heater
// per bsec_sensor_control(); forced mode is split into trigger and fetch.
// BSEC gets a zero heat-source input: its T/RH carry no user offset, so
// fill_derived() applies env.temp_offset_c exactly once. Sensors task only.
class Bme688Bsec final : public IBme688Backend {
 public:
  Bme688Bsec(II2c& bus, BsecStateStore& store) : store_(store) {
    link_.bus = &bus;
  }

  bool begin(uint64_t now_us) override;
  BackendStatus run(uint64_t now_us, Bme688Output& out) override;
  uint64_t next_due_us() const override { return due_us_; }

  // Planned reboot: persist the learned state now (skipped while unusable).
  void save_state_now(uint64_t now_us);

 private:
  enum class Phase : uint8_t { Control, Measuring };
  enum class Mode : uint8_t { Sleep, Forced, Parallel };

  bool init_library(bool restore);
  bool subscribe();
  BackendStatus control(uint64_t now_us, Bme688Output& out);
  BackendStatus finish_forced(uint64_t now_us, Bme688Output& out);
  BackendStatus read_and_process(int64_t ts_ns, uint32_t process,
                                 uint8_t mode, Bme688Output& out);
  bool feed(int64_t ts_ns, uint32_t process, const bme68x_data& d,
            uint8_t mode, Bme688Output& out);
  bool apply_forced(uint64_t now_us);
  bool apply_parallel();
  void put_asleep();
  void save_state(uint64_t now_us);

  BsecStateStore& store_;
  StateSavePolicy policy_;
  Bme68xLink link_;
  bme68x_dev dev_{};
  bme68x_conf conf_{};
  bme68x_heatr_conf heater_{};
  bsec_bme_settings_t st_{};
  Phase phase_ = Phase::Control;
  Mode mode_ = Mode::Sleep;
  bool begun_ = false;
  bool version_logged_ = false;
  uint8_t accuracy_ = 0xFF;
  int64_t trigger_ns_ = 0;
  uint32_t process_ = 0;
  uint64_t next_call_us_ = 0;
  uint64_t ready_us_ = 0;
  uint64_t due_us_ = 0;
  // Shared by every BSEC config/state call; BSEC needs this much scratch.
  alignas(8) std::array<uint8_t, BSEC_MAX_WORKBUFFER_SIZE> work_{};
};

}  // namespace e4m::sensors

#endif
