#include <unity.h>

#include <cmath>
#include <vector>

#include "e4m/ports.hpp"
#include "e4m/sensors/derived.hpp"
#include "e4m/sensors/env4.hpp"
#include "e4m/sensors/scheduler.hpp"
#include "e4m/product_events.hpp"
#include "fake_clock.hpp"
#include "sensors_fake_env.hpp"
#include "sensors_fake_env4_chips.hpp"
#include "sensors_fake_i2c.hpp"
#include "suites.hpp"

namespace {

using e4m::EnvReading;
using e4m::SensorKind;
using e4m::fakes::FakeClock;
using e4m::fakes::FakeEnvSensor;
using e4m::fakes::FakeI2c;
using e4m::fakes::RecordingSink;
using namespace e4m::sensors;

constexpr uint64_t kSec = 1000000;
constexpr uint64_t kBoot = 1000;  // first tick happens 1 ms after "power on"

// Event-driven loop: tick, then jump the fake clock to the returned wake
// time (plus optional jitter), exactly as a sleeping task would.
template <typename Sensor>
struct Sim {
  FakeClock clock;
  Sensor& sensor;
  RecordingSink sink{clock};
  SensorScheduler sched;
  uint32_t rng = 1;
  uint64_t jitter_max_us = 0;

  explicit Sim(Sensor& s, SchedulerConfig cfg = {}, uint64_t base_us = 0)
      : sensor(s), sched(s, sink, cfg) {
    clock.advance_us(base_us + kBoot);
  }

  uint64_t jitter() {
    rng = rng * 1664525u + 1013904223u;
    return jitter_max_us == 0 ? 0 : (rng >> 8) % (jitter_max_us + 1);
  }

  void run_until(uint64_t t_us) {
    for (uint64_t guard = 0; guard < 5000000; ++guard) {
      const uint64_t wake = sched.tick(clock.now_us());
      if (wake > t_us) {
        if (t_us > clock.now_us()) clock.advance_us(t_us - clock.now_us());
        return;
      }
      const uint64_t target = wake + jitter();
      if (target > clock.now_us()) clock.advance_us(target - clock.now_us());
    }
    TEST_FAIL_MESSAGE("scheduler loop did not converge");
  }
};

std::vector<uint64_t> reading_times(const RecordingSink& sink) {
  std::vector<uint64_t> out;
  for (const auto& e : sink.events) {
    if (!e.is_presence) out.push_back(e.reading.at_us);
  }
  return out;
}

void test_boot_probe_then_steady_readings() {
  FakeEnvSensor sensor;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(21 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, sensor.begin_times.size());
  TEST_ASSERT_EQUAL_UINT64(kBoot, sensor.begin_times[0]);
  TEST_ASSERT_TRUE(sim.sched.present());
  const auto seq = sim.sink.presence_sequence();
  TEST_ASSERT_EQUAL_UINT32(1, seq.size());
  TEST_ASSERT_TRUE(seq[0]);
  TEST_ASSERT_TRUE(sim.sink.events[0].is_presence);  // before any reading
  TEST_ASSERT_EQUAL(SensorKind::Env4, sim.sink.events[0].kind);
  // Readings at boot + 0, 5, 10, 15, 20 s.
  const auto t = reading_times(sim.sink);
  TEST_ASSERT_EQUAL_UINT32(5, t.size());
  for (size_t i = 0; i < t.size(); ++i) {
    TEST_ASSERT_EQUAL_UINT64(kBoot + i * 5 * kSec, t[i]);
  }
}

void test_absent_sensor_probes_every_minute_and_emits_nothing() {
  FakeEnvSensor sensor;
  sensor.plugged = false;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(300 * kSec);
  TEST_ASSERT_FALSE(sim.sched.present());
  TEST_ASSERT_EQUAL_UINT32(0, sim.sink.events.size());
  // Probes at boot, +60, +120, ... +300 (no drift, no extra ones).
  TEST_ASSERT_EQUAL_UINT32(5, sensor.begin_times.size());
  for (size_t i = 0; i < sensor.begin_times.size(); ++i) {
    TEST_ASSERT_EQUAL_UINT64(kBoot + i * 60 * kSec, sensor.begin_times[i]);
  }
  TEST_ASSERT_EQUAL_UINT32(0, sensor.poll_times.size());
}

void test_hot_plug_is_found_by_next_probe() {
  FakeEnvSensor sensor;
  sensor.plugged = false;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(100 * kSec);
  sensor.plugged = true;
  sim.run_until(130 * kSec);
  TEST_ASSERT_TRUE(sim.sched.present());
  const auto seq = sim.sink.presence_sequence();
  TEST_ASSERT_EQUAL_UINT32(1, seq.size());
  TEST_ASSERT_TRUE(seq[0]);
  // Found at the probe after the plug-in (boot + 120 s), readings follow.
  TEST_ASSERT_EQUAL_UINT64(kBoot + 120 * kSec, sim.sink.events[0].at_us);
  TEST_ASSERT_TRUE(sim.sink.readings >= 2);
  TEST_ASSERT_EQUAL_UINT64(kBoot + 120 * kSec,
                           reading_times(sim.sink).front());
}

void test_nack_burst_below_limit_is_tolerated() {
  FakeEnvSensor sensor;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(12 * kSec);  // reads at +0, 5, 10
  TEST_ASSERT_EQUAL_UINT32(3, sim.sink.readings);
  for (int burst = 0; burst < 3; ++burst) {
    sensor.failing = true;
    sim.run_until(sim.clock.now_us() + 10 * kSec);  // two failed polls
    sensor.failing = false;
    sim.run_until(sim.clock.now_us() + 10 * kSec);  // recovers, resets count
  }
  TEST_ASSERT_TRUE(sim.sched.present());
  const auto seq = sim.sink.presence_sequence();
  TEST_ASSERT_EQUAL_UINT32(1, seq.size());
  TEST_ASSERT_TRUE(seq[0]);
  TEST_ASSERT_EQUAL_UINT32(1, sensor.begin_times.size());
}

void test_failure_limit_marks_absent_then_recovers() {
  FakeEnvSensor sensor;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(12 * kSec);
  sensor.plugged = false;  // unplugged: polls fail, probes fail
  sim.run_until(30 * kSec);
  // The third failed poll (+15, +20, +25 s) drops the sensor.
  TEST_ASSERT_FALSE(sim.sched.present());
  auto seq = sim.sink.presence_sequence();
  TEST_ASSERT_EQUAL_UINT32(2, seq.size());
  TEST_ASSERT_FALSE(seq[1]);
  const auto& loss = sim.sink.events.back();
  TEST_ASSERT_TRUE(loss.is_presence);
  TEST_ASSERT_EQUAL_UINT64(kBoot + 25 * kSec, loss.at_us);
  TEST_ASSERT_EQUAL(SensorKind::Env4, loss.kind);
  const size_t readings = sim.sink.readings;

  sim.run_until(100 * kSec);  // probe at +85 s fails, nothing is emitted
  TEST_ASSERT_EQUAL_UINT32(2, sim.sink.presence_sequence().size());
  TEST_ASSERT_EQUAL_UINT32(readings, sim.sink.readings);
  sensor.plugged = true;
  sim.run_until(150 * kSec);
  seq = sim.sink.presence_sequence();
  TEST_ASSERT_EQUAL_UINT32(3, seq.size());
  TEST_ASSERT_TRUE(seq[2]);
  TEST_ASSERT_EQUAL_UINT32(3, sensor.begin_times.size());
  TEST_ASSERT_EQUAL_UINT64(kBoot + 25 * kSec + 60 * kSec,
                           sensor.begin_times[1]);
  TEST_ASSERT_EQUAL_UINT64(kBoot + 25 * kSec + 120 * kSec,
                           sensor.begin_times[2]);
  TEST_ASSERT_TRUE(sim.sink.readings > readings);
}

void test_flapping_sensor_is_probed_at_most_once_a_minute() {
  FakeEnvSensor sensor;
  sensor.failing = true;  // answers the probe, fails every poll
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(1200 * kSec);
  TEST_ASSERT_TRUE(sensor.begin_times.size() >= 15);
  for (size_t i = 1; i < sensor.begin_times.size(); ++i) {
    TEST_ASSERT_TRUE(sensor.begin_times[i] - sensor.begin_times[i - 1] >=
                     60 * kSec);
  }
  const auto seq = sim.sink.presence_sequence();
  for (size_t i = 0; i < seq.size(); ++i) {
    TEST_ASSERT_EQUAL_INT(i % 2 == 0, seq[i]);  // strictly true,false,...
  }
  TEST_ASSERT_EQUAL_UINT32(0, sim.sink.readings);
}

void test_quiet_sensor_without_failures_stays_present() {
  FakeEnvSensor sensor;
  sensor.quiet = true;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(3600 * kSec);
  TEST_ASSERT_TRUE(sim.sched.present());
  TEST_ASSERT_EQUAL_UINT32(1, sim.sink.presence_sequence().size());
  TEST_ASSERT_EQUAL_UINT32(1, sensor.begin_times.size());
  TEST_ASSERT_EQUAL_UINT32(720, sensor.poll_times.size());
}

void test_failure_limit_is_configurable_and_zero_means_one() {
  for (uint32_t limit : {0u, 1u}) {
    FakeEnvSensor sensor;
    SchedulerConfig cfg;
    cfg.max_failures = limit;
    Sim<FakeEnvSensor> sim(sensor, cfg);
    sim.run_until(7 * kSec);
    sensor.failing = true;
    sim.run_until(12 * kSec);  // one failed poll at +10 s
    TEST_ASSERT_FALSE(sim.sched.present());
  }
  FakeEnvSensor sensor;
  SchedulerConfig cfg;
  cfg.max_failures = 5;
  Sim<FakeEnvSensor> sim(sensor, cfg);
  sim.run_until(7 * kSec);
  sensor.failing = true;
  sim.run_until(30 * kSec);  // four failed polls
  TEST_ASSERT_TRUE(sim.sched.present());
  sim.run_until(40 * kSec);
  TEST_ASSERT_FALSE(sim.sched.present());
}

void test_probe_period_is_configurable() {
  FakeEnvSensor sensor;
  sensor.plugged = false;
  SchedulerConfig cfg;
  cfg.probe_period_us = 10 * kSec;
  Sim<FakeEnvSensor> sim(sensor, cfg);
  sim.run_until(35 * kSec);
  TEST_ASSERT_EQUAL_UINT32(4, sensor.begin_times.size());
}

void test_tick_reports_next_wake_and_is_idempotent() {
  FakeEnvSensor sensor;
  FakeClock clock;
  RecordingSink sink(clock);
  SensorScheduler sched(sensor, sink);
  // Probe succeeds; the sensor is due immediately.
  TEST_ASSERT_EQUAL_UINT64(kBoot, sched.tick(kBoot));
  TEST_ASSERT_EQUAL_UINT64(kBoot + 5 * kSec, sched.tick(kBoot));
  TEST_ASSERT_EQUAL_UINT64(kBoot + 5 * kSec, sched.next_wake_us());
  // Repeated ticks at the same or an earlier-than-due time do nothing.
  for (int i = 0; i < 5; ++i) sched.tick(kBoot + 2 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1, sensor.begin_times.size());
  TEST_ASSERT_EQUAL_UINT32(1, sensor.poll_times.size());
  TEST_ASSERT_EQUAL_UINT32(1, sink.readings);

  FakeEnvSensor gone;
  gone.plugged = false;
  RecordingSink sink2(clock);
  SensorScheduler sched2(gone, sink2);
  TEST_ASSERT_EQUAL_UINT64(kBoot + 60 * kSec, sched2.tick(kBoot));
  TEST_ASSERT_EQUAL_UINT64(kBoot + 60 * kSec, sched2.tick(kBoot + 1));
  TEST_ASSERT_EQUAL_UINT32(1, gone.begin_times.size());
}

void test_long_stall_causes_one_action_not_a_burst() {
  FakeEnvSensor gone;
  gone.plugged = false;
  FakeClock clock;
  RecordingSink sink(clock);
  SensorScheduler sched(gone, sink);
  sched.tick(kBoot);
  const uint64_t later = kBoot + 3600 * kSec;
  TEST_ASSERT_EQUAL_UINT64(later + 60 * kSec, sched.tick(later));
  TEST_ASSERT_EQUAL_UINT32(2, gone.begin_times.size());

  FakeEnvSensor live;
  RecordingSink sink2(clock);
  SensorScheduler sched2(live, sink2);
  sched2.tick(kBoot);
  sched2.tick(kBoot);
  TEST_ASSERT_EQUAL_UINT64(later + 5 * kSec, sched2.tick(later));
  TEST_ASSERT_EQUAL_UINT32(2, live.poll_times.size());
}

void test_derived_values_and_offset_are_applied_to_readings() {
  FakeEnvSensor sensor;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s;
  s.temp_offset_c = -1.5f;
  sim.sched.set_settings(s);
  sim.run_until(12 * kSec);  // three readings
  s.temp_offset_c = 2.0f;
  sim.sched.set_settings(s);
  sim.run_until(22 * kSec);  // two more
  std::vector<EnvReading> r;
  for (const auto& e : sim.sink.events) {
    if (!e.is_presence) r.push_back(e.reading);
  }
  TEST_ASSERT_EQUAL_UINT32(5, r.size());
  // Measured 23 C / 50 %: the air's dew point does not depend on the offset.
  const float dew = dew_point_c(23.0f, 50.0f);
  for (size_t i = 0; i < 3; ++i) {
    TEST_ASSERT_EQUAL_FLOAT(21.5f, r[i].t_c);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 54.777f, r[i].rh_pct);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, dew, r[i].dew_point_c);
  }
  for (size_t i = 3; i < 5; ++i) {
    TEST_ASSERT_EQUAL_FLOAT(25.0f, r[i].t_c);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 44.3427f, r[i].rh_pct);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, dew, r[i].dew_point_c);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.1845f, r[i].abs_humidity_gm3);
  }
  for (const auto& x : r) {
    TEST_ASSERT_TRUE(x.valid_climate);
    TEST_ASSERT_FALSE(x.valid_iaq);
    TEST_ASSERT_EQUAL_FLOAT(101325.0f, x.p_pa);
  }
}

void test_implausible_reading_is_marked_not_valid() {
  FakeEnvSensor sensor;
  sensor.sample.t_c = 120.0f;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(1 * kSec);
  const auto* last = sim.sink.last_reading();
  TEST_ASSERT_NOT_NULL(last);
  TEST_ASSERT_FALSE(last->reading.valid_climate);
  TEST_ASSERT_TRUE(std::isnan(last->reading.dew_point_c));
}

void test_presence_event_carries_sensor_kind() {
  FakeEnvSensor sensor(5 * kSec, SensorKind::Bme688);
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(1 * kSec);
  TEST_ASSERT_EQUAL(SensorKind::Bme688, sim.sink.events[0].kind);
}

// 24 simulated hours with up to 3 ms of scheduling lateness per wake-up: the
// phase must stay anchored (no accumulated drift) and no sample is lost.
void test_no_drift_over_24_hours() {
  FakeEnvSensor sensor;
  Sim<FakeEnvSensor> sim(sensor);
  sim.jitter_max_us = 3000;
  sim.run_until(24 * 3600 * kSec);
  const auto t = reading_times(sim.sink);
  TEST_ASSERT_EQUAL_UINT32(17280, t.size());
  for (size_t n = 0; n < t.size(); ++n) {
    const uint64_t nominal = kBoot + n * 5 * kSec;
    TEST_ASSERT_TRUE(t[n] >= nominal);
    TEST_ASSERT_TRUE(t[n] - nominal <= 3000);
  }
  TEST_ASSERT_EQUAL_UINT32(1, sensor.begin_times.size());
  TEST_ASSERT_EQUAL_UINT32(1, sim.sink.presence_sequence().size());
}

void test_absent_probing_does_not_drift_over_24_hours() {
  FakeEnvSensor sensor;
  sensor.plugged = false;
  Sim<FakeEnvSensor> sim(sensor);
  sim.jitter_max_us = 3000;
  sim.run_until(24 * 3600 * kSec);
  TEST_ASSERT_EQUAL_UINT32(1440, sensor.begin_times.size());
  for (size_t n = 0; n < sensor.begin_times.size(); ++n) {
    const uint64_t nominal = kBoot + n * 60 * kSec;
    TEST_ASSERT_TRUE(sensor.begin_times[n] >= nominal);
    TEST_ASSERT_TRUE(sensor.begin_times[n] - nominal <= 3000);
  }
  TEST_ASSERT_EQUAL_UINT32(0, sim.sink.events.size());
}

void test_env4_over_i2c_for_24_hours() {
  FakeI2c bus;
  bus.set_logging(false);
  e4m::fakes::attach_sht40(bus);
  e4m::fakes::attach_bmp280(bus);
  Env4Sensor sensor(bus);
  Sim<Env4Sensor> sim(sensor);
  sim.jitter_max_us = 3000;
  EnvSettingsView s;
  s.temp_offset_c = -1.0f;
  sim.sched.set_settings(s);
  sim.run_until(24 * 3600 * kSec);

  TEST_ASSERT_EQUAL_UINT32(1, sim.sink.presence_sequence().size());
  const auto t = reading_times(sim.sink);
  TEST_ASSERT_EQUAL_UINT32(17280, t.size());
  // First reading waits for the BMP280's first conversion (50 ms).
  TEST_ASSERT_TRUE(t[0] >= kBoot + 50000 && t[0] <= kBoot + 50000 + 3000);
  for (size_t n = 1; n < t.size(); ++n) {
    const uint64_t nominal = kBoot + n * 5 * kSec;
    TEST_ASSERT_TRUE(t[n] >= nominal + 10000);
    TEST_ASSERT_TRUE(t[n] - nominal <= 10000 + 6000);
  }
  for (const auto& e : sim.sink.events) {
    if (e.is_presence) continue;
    TEST_ASSERT_TRUE(e.reading.valid_climate);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 24.0f, e.reading.t_c);  // 25.0 - 1.0
    // 49 % at 25 C measured is about 52.0 % at the ambient 24 C.
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 52.02f, e.reading.rh_pct);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 100653.27f, e.reading.p_pa);
  }
  TEST_ASSERT_TRUE(bus.txn_count() >= 3 * 17280);
}

void test_env4_partial_unit_through_scheduler() {
  {
    FakeI2c bus;  // BMP280 only: T and p, no RH-derived values, not valid
    e4m::fakes::attach_bmp280(bus);
    Env4Sensor sensor(bus);
    Sim<Env4Sensor> sim(sensor);
    sim.run_until(12 * kSec);
    const auto* last = sim.sink.last_reading();
    TEST_ASSERT_NOT_NULL(last);
    TEST_ASSERT_FLOAT_WITHIN(0.005f, 25.08f, last->reading.t_c);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 100653.27f, last->reading.p_pa);
    TEST_ASSERT_TRUE(std::isnan(last->reading.rh_pct));
    TEST_ASSERT_TRUE(std::isnan(last->reading.dew_point_c));
    TEST_ASSERT_TRUE(std::isnan(last->reading.abs_humidity_gm3));
    TEST_ASSERT_FALSE(last->reading.valid_climate);
  }
  {
    FakeI2c bus;  // SHT40 only: T, RH, dew point, no pressure
    e4m::fakes::attach_sht40(bus);
    Env4Sensor sensor(bus);
    Sim<Env4Sensor> sim(sensor);
    sim.run_until(12 * kSec);
    const auto* last = sim.sink.last_reading();
    TEST_ASSERT_NOT_NULL(last);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 25.0f, last->reading.t_c);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 49.0f, last->reading.rh_pct);
    TEST_ASSERT_TRUE(std::isnan(last->reading.p_pa));
    TEST_ASSERT_FALSE(std::isnan(last->reading.dew_point_c));
    TEST_ASSERT_FALSE(last->reading.valid_climate);
  }
}

void test_env4_hot_plug_and_loss_through_scheduler() {
  FakeI2c bus;
  Env4Sensor sensor(bus);
  Sim<Env4Sensor> sim(sensor);
  sim.run_until(100 * kSec);
  TEST_ASSERT_FALSE(sim.sched.present());
  TEST_ASSERT_EQUAL_UINT32(0, sim.sink.events.size());

  e4m::fakes::attach_sht40(bus);
  e4m::fakes::attach_bmp280(bus);
  sim.run_until(130 * kSec);  // probe at boot + 120 s
  TEST_ASSERT_TRUE(sim.sched.present());
  TEST_ASSERT_TRUE(sim.sink.last_reading()->reading.valid_climate);

  bus.detach(e4m::fakes::kEnv4ShtAddr);
  bus.detach(e4m::fakes::kEnv4BmpAddr);
  sim.run_until(160 * kSec);
  TEST_ASSERT_FALSE(sim.sched.present());
  const auto seq = sim.sink.presence_sequence();
  TEST_ASSERT_EQUAL_UINT32(2, seq.size());
  TEST_ASSERT_TRUE(seq[0]);
  TEST_ASSERT_FALSE(seq[1]);
}

// ---- republish for late subscribers (SYS_BOOT_DONE) ----------------------

void test_republish_repeats_presence_and_the_last_reading() {
  FakeEnvSensor sensor;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(12 * kSec);  // presence + readings at +0, 5, 10
  const size_t before = sim.sink.events.size();
  const uint64_t last_at = sim.sink.last_reading()->reading.at_us;

  sim.sched.republish();
  TEST_ASSERT_EQUAL_UINT32(before + 2, sim.sink.events.size());
  const auto& presence = sim.sink.events[before];
  TEST_ASSERT_TRUE(presence.is_presence);
  TEST_ASSERT_TRUE(presence.present);
  TEST_ASSERT_EQUAL(SensorKind::Env4, presence.kind);
  const auto& reading = sim.sink.events[before + 1];
  TEST_ASSERT_FALSE(reading.is_presence);
  TEST_ASSERT_EQUAL_UINT64(last_at, reading.reading.at_us);
  // The schedule is untouched: no extra probe or poll.
  TEST_ASSERT_EQUAL_UINT32(1, sensor.begin_times.size());
  TEST_ASSERT_EQUAL_UINT32(3, sensor.poll_times.size());
  TEST_ASSERT_EQUAL_UINT64(kBoot + 15 * kSec, sim.sched.next_wake_us());
}

void test_republish_of_an_absent_sensor_says_absent_only() {
  FakeEnvSensor sensor;
  sensor.plugged = false;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(10 * kSec);
  TEST_ASSERT_EQUAL_UINT32(0, sim.sink.events.size());
  sim.sched.republish();
  TEST_ASSERT_EQUAL_UINT32(1, sim.sink.events.size());
  TEST_ASSERT_TRUE(sim.sink.events[0].is_presence);
  TEST_ASSERT_FALSE(sim.sink.events[0].present);
}

void test_republish_after_a_loss_has_no_stale_reading() {
  FakeEnvSensor sensor;
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(12 * kSec);
  sensor.plugged = false;
  sim.run_until(30 * kSec);  // dropped at +25 s
  TEST_ASSERT_FALSE(sim.sched.present());
  const size_t before = sim.sink.events.size();
  sim.sched.republish();
  TEST_ASSERT_EQUAL_UINT32(before + 1, sim.sink.events.size());
  TEST_ASSERT_TRUE(sim.sink.events.back().is_presence);
  TEST_ASSERT_FALSE(sim.sink.events.back().present);
}

void test_republish_before_the_first_tick_stays_quiet() {
  FakeEnvSensor sensor;
  FakeClock clock;
  RecordingSink sink(clock);
  SensorScheduler sched(sensor, sink);
  sched.republish();
  TEST_ASSERT_EQUAL_UINT32(0, sink.events.size());
}

void test_republish_applies_no_new_settings_to_the_stored_reading() {
  FakeEnvSensor sensor;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s;
  s.temp_offset_c = -1.5f;
  sim.sched.set_settings(s);
  sim.run_until(2 * kSec);
  s.temp_offset_c = 4.0f;  // changed since: the old reading stays as was
  sim.sched.set_settings(s);
  sim.sched.republish();
  TEST_ASSERT_EQUAL_FLOAT(21.5f, sim.sink.last_reading()->reading.t_c);
}

// ---- clock wrap: the same behaviour when the clock starts near a limit ----

// 2^32 ms and 2^63 us: where 32-bit millisecond and signed 64-bit
// microsecond code breaks. Every run crosses the limit.
constexpr uint64_t kWrapMs32 = 4294967296000ull;       // 2^32 ms in us
constexpr uint64_t kWrapUs63 = uint64_t(1) << 63;
constexpr uint64_t kWrapStarts[] = {kWrapMs32 - 12 * kSec,
                                    kWrapUs63 - 12 * kSec};

void test_wrap_steady_readings_keep_their_cadence() {
  for (uint64_t base : kWrapStarts) {
    FakeEnvSensor sensor;
    Sim<FakeEnvSensor> sim(sensor, {}, base);
    sim.run_until(base + 61 * kSec);
    const auto t = reading_times(sim.sink);
    TEST_ASSERT_EQUAL_UINT32(13, t.size());  // +0 .. +60 s
    for (size_t i = 0; i < t.size(); ++i) {
      TEST_ASSERT_EQUAL_UINT64(base + kBoot + i * 5 * kSec, t[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(1, sensor.begin_times.size());
    TEST_ASSERT_EQUAL_UINT32(1, sim.sink.presence_sequence().size());
  }
}

void test_wrap_absent_probing_keeps_its_period() {
  for (uint64_t base : kWrapStarts) {
    FakeEnvSensor sensor;
    sensor.plugged = false;
    Sim<FakeEnvSensor> sim(sensor, {}, base);
    sim.run_until(base + 301 * kSec);
    TEST_ASSERT_EQUAL_UINT32(6, sensor.begin_times.size());
    for (size_t i = 0; i < sensor.begin_times.size(); ++i) {
      TEST_ASSERT_EQUAL_UINT64(base + kBoot + i * 60 * kSec,
                               sensor.begin_times[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(0, sim.sink.events.size());
  }
}

void test_wrap_failure_loss_and_recovery() {
  for (uint64_t base : kWrapStarts) {
    FakeEnvSensor sensor;
    Sim<FakeEnvSensor> sim(sensor, {}, base);
    sim.run_until(base + 12 * kSec);
    sensor.plugged = false;
    sim.run_until(base + 30 * kSec);
    TEST_ASSERT_FALSE(sim.sched.present());
    const auto seq = sim.sink.presence_sequence();
    TEST_ASSERT_EQUAL_UINT32(2, seq.size());
    TEST_ASSERT_EQUAL_UINT64(base + kBoot + 25 * kSec,
                             sim.sink.events.back().at_us);
    sim.run_until(base + 100 * kSec);  // the probe at +85 s fails
    sensor.plugged = true;
    sim.run_until(base + 150 * kSec);
    TEST_ASSERT_TRUE(sim.sched.present());
    TEST_ASSERT_EQUAL_UINT64(base + kBoot + 25 * kSec + 60 * kSec,
                             sensor.begin_times[1]);
    TEST_ASSERT_EQUAL_UINT64(base + kBoot + 25 * kSec + 120 * kSec,
                             sensor.begin_times[2]);
  }
}

void test_wrap_long_stall_causes_one_action() {
  for (uint64_t base : kWrapStarts) {
    FakeEnvSensor live;
    FakeClock clock;
    RecordingSink sink(clock);
    SensorScheduler sched(live, sink);
    sched.tick(base + kBoot);
    sched.tick(base + kBoot);
    const uint64_t later = base + kBoot + 3600 * kSec;
    TEST_ASSERT_EQUAL_UINT64(later + 5 * kSec, sched.tick(later));
    TEST_ASSERT_EQUAL_UINT32(2, live.poll_times.size());
  }
}

void test_wrap_next_wake_matches_the_unwrapped_run() {
  FakeEnvSensor ref_sensor;
  Sim<FakeEnvSensor> ref(ref_sensor);
  ref.run_until(40 * kSec);
  for (uint64_t base : kWrapStarts) {
    FakeEnvSensor sensor;
    Sim<FakeEnvSensor> sim(sensor, {}, base);
    sim.run_until(base + 40 * kSec);
    TEST_ASSERT_EQUAL_UINT32(ref.sink.events.size(), sim.sink.events.size());
    TEST_ASSERT_EQUAL_UINT64(ref.sched.next_wake_us() + base,
                             sim.sched.next_wake_us());
  }
}

void test_wrap_republish_and_jittered_cadence() {
  for (uint64_t base : kWrapStarts) {
    FakeEnvSensor sensor;
    Sim<FakeEnvSensor> sim(sensor, {}, base);
    sim.jitter_max_us = 3000;
    sim.run_until(base + 3600 * kSec);
    const auto t = reading_times(sim.sink);
    TEST_ASSERT_EQUAL_UINT32(720, t.size());
    for (size_t n = 0; n < t.size(); ++n) {
      const uint64_t nominal = base + kBoot + n * 5 * kSec;
      TEST_ASSERT_TRUE(t[n] >= nominal);
      TEST_ASSERT_TRUE(t[n] - nominal <= 3000);
    }
    const size_t before = sim.sink.events.size();
    sim.sched.republish();
    TEST_ASSERT_EQUAL_UINT32(before + 2, sim.sink.events.size());
  }
}


// ---- demand flags -----------------------------------------------------------

// 2026-01-15 12:00 UTC.
constexpr int64_t kJanuary = 1768478400;

// Season mode with winter all year, so humidity may switch the flag.
EnvSettingsView winter_all_year() {
  EnvSettingsView s;
  s.demand.season_on = true;
  s.demand.winter_from = 1;
  s.demand.winter_to = 12;
  return s;
}

std::vector<EnvReading> readings_of(const RecordingSink& sink) {
  std::vector<EnvReading> out;
  for (const auto& e : sink.events) {
    if (!e.is_presence) out.push_back(e.reading);
  }
  return out;
}

void test_demand_flags_are_set_before_the_reading_is_reported() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 70.0f;
  Sim<FakeEnvSensor> sim(sensor);
  sim.sched.set_settings(winter_all_year());
  sim.sched.set_wall_clock(kJanuary);
  sim.run_until(910 * kSec);  // default dwell 900 s, a reading every 5 s
  const auto r = readings_of(sim.sink);
  TEST_ASSERT_EQUAL_UINT32(182, r.size());
  for (const EnvReading& e : r) {
    TEST_ASSERT_EQUAL_INT8(e.at_us >= kBoot + 900 * kSec ? 1 : 0, e.ventilate);
    TEST_ASSERT_EQUAL_INT8(0, e.humidify);
  }
}

void test_demand_flags_are_unknown_for_an_implausible_reading() {
  FakeEnvSensor sensor;
  sensor.sample.p_pa = 1.0f;  // outside the sensor's range
  Sim<FakeEnvSensor> sim(sensor);
  sim.run_until(2 * kSec);
  TEST_ASSERT_EQUAL_INT8(-1, sim.sink.last_reading()->reading.ventilate);
  TEST_ASSERT_EQUAL_INT8(-1, sim.sink.last_reading()->reading.humidify);
}

void test_demand_flags_judge_the_ambient_humidity() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 58.0f;  // below 60 as measured
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s = winter_all_year();
  s.temp_offset_c = -1.0f;  // about 62 % at the cooler ambient temperature
  s.demand.dwell_s = 0;
  sim.sched.set_settings(s);
  sim.sched.set_wall_clock(kJanuary);
  sim.run_until(2 * kSec);
  TEST_ASSERT_TRUE(sim.sink.last_reading()->reading.rh_pct > 60.0f);
  TEST_ASSERT_EQUAL_INT8(1, sim.sink.last_reading()->reading.ventilate);
}

void test_demand_thresholds_change_without_losing_the_state() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 70.0f;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s = winter_all_year();
  s.demand.dwell_s = 10;
  sim.sched.set_settings(s);
  sim.sched.set_wall_clock(kJanuary);
  sim.run_until(12 * kSec);
  TEST_ASSERT_EQUAL_INT8(1, sim.sink.last_reading()->reading.ventilate);
  s.demand.vent_rh_on = 80;
  sim.sched.set_settings(s);  // 70 % is in between now
  sim.run_until(60 * kSec);
  TEST_ASSERT_EQUAL_INT8(1, sim.sink.last_reading()->reading.ventilate);
  s.demand.vent_rh_off = 75;
  sim.sched.set_settings(s);  // off after the dwell
  sim.run_until(80 * kSec);
  TEST_ASSERT_EQUAL_INT8(0, sim.sink.last_reading()->reading.ventilate);
}

void test_demand_starts_over_after_a_sensor_loss() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 70.0f;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s = winter_all_year();
  s.demand.dwell_s = 10;
  sim.sched.set_settings(s);
  sim.sched.set_wall_clock(kJanuary);
  sim.run_until(22 * kSec);
  TEST_ASSERT_EQUAL_INT8(1, sim.sink.last_reading()->reading.ventilate);
  sensor.plugged = false;
  sim.run_until(40 * kSec);
  TEST_ASSERT_FALSE(sim.sched.present());
  sensor.plugged = true;
  sensor.sample.rh_pct = 56.0f;  // in between: must not inherit "on"
  const size_t before = sim.sink.readings;
  sim.run_until(200 * kSec);
  TEST_ASSERT_TRUE(sim.sink.readings > before);
  TEST_ASSERT_EQUAL_INT8(0, sim.sink.last_reading()->reading.ventilate);
}

void test_republish_carries_the_demand_flags() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 20.0f;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s;
  s.demand.dwell_s = 0;
  sim.sched.set_settings(s);
  sim.run_until(2 * kSec);
  sim.sched.republish();
  TEST_ASSERT_EQUAL_INT8(0, sim.sink.last_reading()->reading.ventilate);
  TEST_ASSERT_EQUAL_INT8(1, sim.sink.last_reading()->reading.humidify);
}

void test_wrap_demand_dwell_is_exact() {
  for (uint64_t base : {kWrapMs32 - 150 * kSec, kWrapUs63 - 150 * kSec}) {
    FakeEnvSensor sensor;
    sensor.sample.rh_pct = 70.0f;
    Sim<FakeEnvSensor> sim(sensor, {}, base);
    sim.sched.set_settings(winter_all_year());
    sim.sched.set_wall_clock(kJanuary);
    sim.run_until(base + 896 * kSec);
    TEST_ASSERT_EQUAL_INT8(0, sim.sink.last_reading()->reading.ventilate);
    sim.run_until(base + kBoot + 900 * kSec);
    TEST_ASSERT_EQUAL_INT8(1, sim.sink.last_reading()->reading.ventilate);
  }
}

// ---- outdoor input and wall clock -------------------------------------------

EnvSettingsView season(uint8_t from, uint8_t to) {
  EnvSettingsView s;
  s.demand.season_on = true;
  s.demand.winter_from = from;
  s.demand.winter_to = to;
  s.demand.dwell_s = 0;
  return s;
}

int8_t vent_after(Sim<FakeEnvSensor>& sim) {
  sim.run_until(2 * kSec);
  return sim.sink.last_reading()->reading.ventilate;
}

void test_the_season_follows_the_wall_clock() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 70.0f;
  Sim<FakeEnvSensor> in_season(sensor);
  in_season.sched.set_settings(season(11, 3));
  in_season.sched.set_wall_clock(kJanuary);
  TEST_ASSERT_EQUAL_INT8(1, vent_after(in_season));

  Sim<FakeEnvSensor> summer(sensor);
  summer.sched.set_settings(season(11, 3));
  summer.sched.set_wall_clock(kJanuary + 181 * 86400);  // mid-July
  TEST_ASSERT_EQUAL_INT8(0, vent_after(summer));
}

void test_no_wall_clock_means_out_of_season() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 70.0f;
  Sim<FakeEnvSensor> sim(sensor);
  sim.sched.set_settings(season(1, 12));
  TEST_ASSERT_EQUAL_INT8(0, vent_after(sim));  // clock still at 1970
  sim.sched.set_wall_clock(kJanuary);
  sim.run_until(8 * kSec);
  TEST_ASSERT_EQUAL_INT8(1, sim.sink.last_reading()->reading.ventilate);
}

void test_the_month_is_the_local_one() {
  // 2026-03-31 23:30 UTC: still March at UTC, April at +02:00.
  constexpr int64_t kLateMarch = 1774999800;
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 70.0f;
  Sim<FakeEnvSensor> utc(sensor);
  EnvSettingsView s = season(11, 3);
  utc.sched.set_settings(s);
  utc.sched.set_wall_clock(kLateMarch);
  TEST_ASSERT_EQUAL_INT8(1, vent_after(utc));

  Sim<FakeEnvSensor> east(sensor);
  s.tz = e4m::units::TzRule{120, e4m::units::Dst::None};
  east.sched.set_settings(s);
  east.sched.set_wall_clock(kLateMarch);
  TEST_ASSERT_EQUAL_INT8(0, vent_after(east));
}

void test_the_outdoor_value_drives_the_flag_and_is_reported() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 60.0f;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s;
  s.demand.out_src = e4m::OutdoorSource::Mqtt;
  s.demand.dwell_s = 0;
  sim.sched.set_settings(s);
  TEST_ASSERT_EQUAL_INT8(0, vent_after(sim));  // no value yet
  TEST_ASSERT_TRUE(std::isnan(sim.sink.last_reading()->reading.outdoor_c));
  sim.sched.set_outdoor(s.demand.out_src, -5.0f, sim.clock.now_us());
  sim.run_until(8 * kSec);
  TEST_ASSERT_EQUAL_INT8(1, sim.sink.last_reading()->reading.ventilate);
  TEST_ASSERT_EQUAL_FLOAT(-5.0f, sim.sink.last_reading()->reading.outdoor_c);
}

void test_a_stale_outdoor_value_stops_being_used_as_time_passes() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 60.0f;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s;
  s.demand.out_src = e4m::OutdoorSource::Rest;
  s.demand.out_max_age_s = 30;
  s.demand.dwell_s = 0;
  sim.sched.set_settings(s);
  sim.sched.set_outdoor(s.demand.out_src, -5.0f, sim.clock.now_us());
  sim.run_until(20 * kSec);
  TEST_ASSERT_EQUAL_FLOAT(-5.0f, sim.sink.last_reading()->reading.outdoor_c);
  sim.run_until(60 * kSec);
  TEST_ASSERT_TRUE(std::isnan(sim.sink.last_reading()->reading.outdoor_c));
  TEST_ASSERT_EQUAL_INT8(0, sim.sink.last_reading()->reading.ventilate);
}

void test_only_the_configured_source_is_heard() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 60.0f;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s;
  s.demand.out_src = e4m::OutdoorSource::Mqtt;
  s.demand.dwell_s = 0;
  sim.sched.set_settings(s);
  sim.sched.set_outdoor(e4m::OutdoorSource::Rest, -5.0f, sim.clock.now_us());
  sim.sched.set_outdoor(e4m::OutdoorSource::None, -5.0f, sim.clock.now_us());
  sim.run_until(8 * kSec);
  TEST_ASSERT_TRUE(std::isnan(sim.sink.last_reading()->reading.outdoor_c));
  sim.sched.set_outdoor(e4m::OutdoorSource::Mqtt, -5.0f, sim.clock.now_us());
  sim.run_until(16 * kSec);
  TEST_ASSERT_EQUAL_FLOAT(-5.0f, sim.sink.last_reading()->reading.outdoor_c);
}

void test_changing_the_source_forgets_the_old_value() {
  FakeEnvSensor sensor;
  sensor.sample.rh_pct = 60.0f;
  Sim<FakeEnvSensor> sim(sensor);
  EnvSettingsView s;
  s.demand.out_src = e4m::OutdoorSource::Mqtt;
  s.demand.dwell_s = 0;
  sim.sched.set_settings(s);
  sim.sched.set_outdoor(e4m::OutdoorSource::Mqtt, -5.0f, sim.clock.now_us());
  sim.run_until(8 * kSec);
  TEST_ASSERT_EQUAL_FLOAT(-5.0f, sim.sink.last_reading()->reading.outdoor_c);
  s.demand.out_src = e4m::OutdoorSource::Rest;
  sim.sched.set_settings(s);
  sim.run_until(16 * kSec);
  TEST_ASSERT_TRUE(std::isnan(sim.sink.last_reading()->reading.outdoor_c));
  // Other changes to the settings keep the value.
  sim.sched.set_outdoor(e4m::OutdoorSource::Rest, -3.0f, sim.clock.now_us());
  s.demand.wall_factor_pct = 60;
  sim.sched.set_settings(s);
  sim.run_until(24 * kSec);
  TEST_ASSERT_EQUAL_FLOAT(-3.0f, sim.sink.last_reading()->reading.outdoor_c);
}

}  // namespace

void run_scheduler_tests() {
  RUN_TEST(test_boot_probe_then_steady_readings);
  RUN_TEST(test_absent_sensor_probes_every_minute_and_emits_nothing);
  RUN_TEST(test_hot_plug_is_found_by_next_probe);
  RUN_TEST(test_nack_burst_below_limit_is_tolerated);
  RUN_TEST(test_failure_limit_marks_absent_then_recovers);
  RUN_TEST(test_flapping_sensor_is_probed_at_most_once_a_minute);
  RUN_TEST(test_quiet_sensor_without_failures_stays_present);
  RUN_TEST(test_failure_limit_is_configurable_and_zero_means_one);
  RUN_TEST(test_probe_period_is_configurable);
  RUN_TEST(test_tick_reports_next_wake_and_is_idempotent);
  RUN_TEST(test_long_stall_causes_one_action_not_a_burst);
  RUN_TEST(test_derived_values_and_offset_are_applied_to_readings);
  RUN_TEST(test_implausible_reading_is_marked_not_valid);
  RUN_TEST(test_presence_event_carries_sensor_kind);
  RUN_TEST(test_no_drift_over_24_hours);
  RUN_TEST(test_absent_probing_does_not_drift_over_24_hours);
  RUN_TEST(test_env4_over_i2c_for_24_hours);
  RUN_TEST(test_env4_partial_unit_through_scheduler);
  RUN_TEST(test_env4_hot_plug_and_loss_through_scheduler);
  RUN_TEST(test_republish_repeats_presence_and_the_last_reading);
  RUN_TEST(test_republish_of_an_absent_sensor_says_absent_only);
  RUN_TEST(test_republish_after_a_loss_has_no_stale_reading);
  RUN_TEST(test_republish_before_the_first_tick_stays_quiet);
  RUN_TEST(test_republish_applies_no_new_settings_to_the_stored_reading);
  RUN_TEST(test_wrap_steady_readings_keep_their_cadence);
  RUN_TEST(test_wrap_absent_probing_keeps_its_period);
  RUN_TEST(test_wrap_failure_loss_and_recovery);
  RUN_TEST(test_wrap_long_stall_causes_one_action);
  RUN_TEST(test_wrap_next_wake_matches_the_unwrapped_run);
  RUN_TEST(test_wrap_republish_and_jittered_cadence);
  RUN_TEST(test_demand_flags_are_set_before_the_reading_is_reported);
  RUN_TEST(test_demand_flags_are_unknown_for_an_implausible_reading);
  RUN_TEST(test_demand_flags_judge_the_ambient_humidity);
  RUN_TEST(test_demand_thresholds_change_without_losing_the_state);
  RUN_TEST(test_demand_starts_over_after_a_sensor_loss);
  RUN_TEST(test_republish_carries_the_demand_flags);
  RUN_TEST(test_wrap_demand_dwell_is_exact);
  RUN_TEST(test_the_season_follows_the_wall_clock);
  RUN_TEST(test_no_wall_clock_means_out_of_season);
  RUN_TEST(test_the_month_is_the_local_one);
  RUN_TEST(test_the_outdoor_value_drives_the_flag_and_is_reported);
  RUN_TEST(test_a_stale_outdoor_value_stops_being_used_as_time_passes);
  RUN_TEST(test_only_the_configured_source_is_heard);
  RUN_TEST(test_changing_the_source_forgets_the_old_value);
}
