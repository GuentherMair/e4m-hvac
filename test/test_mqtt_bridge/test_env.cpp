#include <unity.h>

#include <string>
#include <vector>

#include "e4m/product_events.hpp"
#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "mqtt_rig.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using namespace e4m::mqtt_test;

namespace {

size_t docs(const Rig& r) { return r.count("env/state"); }

std::string last_doc(const Rig& r) {
  const auto* m = r.last("env/state");
  return m ? m->payload : std::string("<none>");
}

std::vector<std::string> all_docs(const Rig& r) {
  std::vector<std::string> v;
  for (const auto& m : r.tx.published)
    if (m.topic == r.topic("env/state")) v.push_back(m.payload);
  return v;
}

bool has(const Rig& r, const char* text) {
  return last_doc(r).find(text) != std::string::npos;
}

void present(Rig& r, SensorKind k = SensorKind::Bme688) {
  r.b.on_sensor_present({true, k});
}

// A reading stamped with the fake clock, delivered and flushed.
void feed(Rig& r, float t, float rh, float p_pa) {
  r.b.on_sensor_reading(reading(t, rh, p_pa, r.now()));
  r.settle();
}

EnvReading bsec_reading(uint64_t at_us, uint8_t accuracy, float iaq) {
  EnvReading e = reading(22.0f, 40.0f, 100000.0f, at_us);
  e.gas_ohm = 150000.0f;
  e.iaq = iaq;
  e.static_iaq = iaq + 2.0f;
  e.co2eq_ppm = 500.0f;
  e.bvoc_ppm = 0.5f;
  e.gas_pct = 70.0f;
  e.iaq_accuracy = accuracy;
  e.valid_iaq = accuracy >= 2;
  return e;
}

// Sensor present, MQTT up, first reading published at t = 0.
void run_with_first_reading(Rig& r, float t = 22.0f, float rh = 40.0f,
                            float p = 100000.0f) {
  present(r);
  r.connect();
  feed(r, t, rh, p);
}

void test_availability_online_precedes_the_first_document() {
  Rig r;
  present(r);
  r.connect(true);
  // Present but silent: still offline, so an old retained document from a
  // previous boot cannot pass for current data.
  TEST_ASSERT_EQUAL_STRING("offline", r.last("env/availability")->payload.c_str());
  r.b.on_sensor_reading(reading(22.0f, 40.0f, 100000.0f, 0));
  r.settle();
  TEST_ASSERT_EQUAL(2, r.count("env/availability"));
  TEST_ASSERT_EQUAL(1, docs(r));
  TEST_ASSERT_EQUAL_STRING("online", r.last("env/availability")->payload.c_str());
  TEST_ASSERT_TRUE(r.last("env/availability")->retain);
  TEST_ASSERT_EQUAL(1, r.last("env/availability")->qos);
  TEST_ASSERT_TRUE(r.tx.last_op(r.topic("env/availability")) <
                   r.tx.first_op(r.topic("env/state")));
}

void test_document_is_retained_qos0_and_versioned() {
  Rig r;
  run_with_first_reading(r);
  const auto* m = r.last("env/state");
  TEST_ASSERT_NOT_NULL(m);
  TEST_ASSERT_TRUE(m->retain);
  TEST_ASSERT_EQUAL(0, m->qos);
  TEST_ASSERT_TRUE(m->payload.size() <= 512);
  Doc d;
  TEST_ASSERT_TRUE(parse_into(d, m->payload));
  TEST_ASSERT_EQUAL(1, *d.root().get("schema").as_int64());
  TEST_ASSERT_EQUAL(1, *d.root().get("seq").as_int64());
  TEST_ASSERT_EQUAL(true, *d.root().get("valid").get("climate").as_bool());
  TEST_ASSERT_EQUAL(false, *d.root().get("valid").get("iaq").as_bool());
}

// The IAQ capability is a build fact: without it there is no valid.iaq, in
// the document and in the sensor-loss document.
void test_valid_iaq_is_omitted_on_builds_without_iaq() {
  struct Build {
    SensorKind kind;
    bool bsec2;
    bool iaq;
  };
  for (const Build b : {Build{SensorKind::Env4, false, false},
                        Build{SensorKind::Env4, true, false},  // meaningless
                        Build{SensorKind::Bme688, false, false},
                        Build{SensorKind::Bme688, true, true}}) {
    Rig r;
    r.cfg.sensor_kind = b.kind;
    r.cfg.bsec2 = b.bsec2;
    r.b.configure(r.cfg);
    present(r, b.kind);
    r.connect();
    feed(r, 22.0f, 40.0f, 100000.0f);
    const std::string text = last_doc(r);  // the document views into it
    Doc d;
    TEST_ASSERT_TRUE(parse_into(d, text));
    const json::Value valid = d.root().get("valid");
    TEST_ASSERT_EQUAL(true, *valid.get("climate").as_bool());
    TEST_ASSERT_EQUAL(b.iaq, valid.get("iaq").valid());

    r.advance_s(10);
    r.b.on_sensor_present({false, b.kind});
    r.settle();
    const std::string gone = last_doc(r);
    Doc loss;
    TEST_ASSERT_TRUE(parse_into(loss, gone));
    TEST_ASSERT_EQUAL(false,
                      *loss.root().get("valid").get("climate").as_bool());
    TEST_ASSERT_EQUAL(b.iaq, loss.root().get("valid").get("iaq").valid());
  }
}

void test_unavailable_fields_are_omitted_never_null_or_nan() {
  Rig r;
  run_with_first_reading(r);  // climate only: no gas, no BSEC fields
  const std::string d = last_doc(r);
  for (const char* k : {"gas_kohm", "\"iaq\":4", "static_iaq", "co2eq", "bvoc",
                        "gas_pct", "iaq_accuracy", "pressure_sl", "\"ts\"",
                        "null", "nan", "NaN", "inf"}) {
    TEST_ASSERT_TRUE_MESSAGE(d.find(k) == std::string::npos, k);
  }
  TEST_ASSERT_TRUE(d.find("\"temperature\":22.0") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("\"humidity\":40.0") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("\"pressure\":1000.0") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("\"dew_point\":9.0") != std::string::npos);
  TEST_ASSERT_TRUE(d.find("\"abs_humidity\":8.0") != std::string::npos);
}

void test_seq_increments_per_publish_and_starts_at_one() {
  Rig r;
  run_with_first_reading(r);
  for (int i = 0; i < 4; ++i) {
    r.advance_s(30);
    feed(r, 22.0f, 40.0f, 100000.0f);
  }
  const auto docs_v = all_docs(r);
  TEST_ASSERT_EQUAL(5, docs_v.size());
  int seq = 1;
  for (const auto& s : docs_v) {
    Doc d;
    TEST_ASSERT_TRUE(parse_into(d, s));
    TEST_ASSERT_EQUAL(seq++, *d.root().get("seq").as_int64());
  }
}

void test_ts_only_after_time_sync_and_follows_the_measurement() {
  Rig r;
  present(r);
  r.connect();
  r.advance_s(10);
  feed(r, 22.0f, 40.0f, 100000.0f);
  TEST_ASSERT_FALSE(has(r, "\"ts\""));

  // SNTP syncs at t = 20 s: epoch 1796050000.
  r.advance_s(10);
  r.b.on_time_synced(1796050000, r.now());
  r.advance_s(30);
  feed(r, 22.0f, 40.0f, 100000.0f);  // measured at t = 50 s
  TEST_ASSERT_TRUE(has(r, "\"ts\":1796050030"));
  TEST_ASSERT_TRUE(has(r, "\"uptime_s\":50"));
}

void test_ts_for_a_reading_measured_before_the_sync() {
  Rig r;
  present(r);
  r.connect();
  r.advance_s(10);
  r.b.on_sensor_reading(reading(22.0f, 40.0f, 100000.0f, r.now()));
  r.b.on_time_synced(1000, 15 * kSec);  // sync stamped 5 s after the reading
  r.settle();
  TEST_ASSERT_TRUE(has(r, "\"ts\":995"));
}

void test_readings_inside_the_deadband_wait_for_the_interval() {
  Rig r;
  run_with_first_reading(r);
  const size_t base = docs(r);
  const float ts[] = {22.1f, 22.15f, 21.9f};
  for (int i = 0; i < 3; ++i) {
    r.advance_s(6);
    feed(r, ts[i], 40.4f, 100020.0f);
  }
  TEST_ASSERT_EQUAL(base, docs(r));  // t = 18 s, nothing significant
  r.advance_s(12);                   // t = 30 s: the interval is due
  feed(r, 22.1f, 40.4f, 100020.0f);
  TEST_ASSERT_EQUAL(base + 1, docs(r));
}

struct DeadbandCase {
  const char* name;
  float t, rh, p;
  bool publish;
};

void test_deadband_thresholds_for_climate() {
  const DeadbandCase cases[] = {
      {"t +0.125", 20.125f, 50.0f, 100000.0f, false},
      {"t +0.25", 20.25f, 50.0f, 100000.0f, true},
      {"t -0.25", 19.75f, 50.0f, 100000.0f, true},
      {"rh +0.5", 20.0f, 50.5f, 100000.0f, false},
      {"rh +1.0", 20.0f, 51.0f, 100000.0f, true},
      {"rh -1.0", 20.0f, 49.0f, 100000.0f, true},
      {"p +49", 20.0f, 50.0f, 100049.0f, false},
      {"p +50", 20.0f, 50.0f, 100050.0f, true},
      {"p -50", 20.0f, 50.0f, 99950.0f, true},
  };
  for (const DeadbandCase& c : cases) {
    Rig r;
    run_with_first_reading(r, 20.0f, 50.0f, 100000.0f);
    const size_t base = docs(r);
    r.advance_s(6);  // past the 5 s minimum gap
    feed(r, c.t, c.rh, c.p);
    TEST_ASSERT_EQUAL_MESSAGE(base + (c.publish ? 1 : 0), docs(r), c.name);
  }
}

void test_deadband_for_iaq_and_gas() {
  struct Case {
    const char* name;
    float iaq;
    float gas;
    bool publish;
  };
  const Case cases[] = {
      {"iaq +9", 59.0f, 150000.0f, false},
      {"iaq +10", 60.0f, 150000.0f, true},
      {"iaq -10", 40.0f, 150000.0f, true},
      {"gas +5%", 50.0f, 157500.0f, false},
      {"gas +12%", 50.0f, 168000.0f, true},
      {"gas -12%", 50.0f, 132000.0f, true},
  };
  for (const Case& c : cases) {
    Rig r;
    present(r);
    r.connect();
    EnvReading e = bsec_reading(r.now(), 3, 50.0f);
    r.b.on_sensor_reading(e);
    r.settle();
    const size_t base = docs(r);
    r.advance_s(6);
    e = bsec_reading(r.now(), 3, c.iaq);
    e.gas_ohm = c.gas;
    r.b.on_sensor_reading(e);
    r.settle();
    TEST_ASSERT_EQUAL_MESSAGE(base + (c.publish ? 1 : 0), docs(r), c.name);
  }
}

EnvReading flagged(uint64_t at_us, int8_t vent, int8_t humid) {
  EnvReading e = reading(22.0f, 40.0f, 100000.0f, at_us);
  e.ventilate = vent;
  e.humidify = humid;
  return e;
}

void test_a_demand_flag_change_is_significant() {
  struct Case {
    const char* name;
    int8_t vent;
    int8_t humid;
    bool publish;
  };
  // From ventilate 0 / humidify 0, measurements unchanged.
  const Case cases[] = {
      {"same", 0, 0, false},      {"vent on", 1, 0, true},
      {"humid on", 0, 1, true},   {"vent unknown", -1, 0, true},
      {"humid unknown", 0, -1, true},
  };
  for (const Case& c : cases) {
    Rig r;
    present(r);
    r.connect();
    r.b.on_sensor_reading(flagged(r.now(), 0, 0));
    r.settle();
    const size_t base = docs(r);
    r.advance_s(6);
    r.b.on_sensor_reading(flagged(r.now(), c.vent, c.humid));
    r.settle();
    TEST_ASSERT_EQUAL_MESSAGE(base + (c.publish ? 1 : 0), docs(r), c.name);
  }
}

void test_a_demand_flag_change_waits_for_the_5_s_gap() {
  Rig r;
  present(r);
  r.connect();
  r.b.on_sensor_reading(flagged(r.now(), 0, 0));
  r.settle();
  r.advance_s(2);
  r.b.on_sensor_reading(flagged(r.now(), 1, 0));
  r.settle();
  TEST_ASSERT_EQUAL(1, docs(r));
  TEST_ASSERT_EQUAL_UINT64(5 * kSec, r.b.next_due_us());
  r.advance_s(3);
  r.settle();
  TEST_ASSERT_EQUAL(2, docs(r));
  TEST_ASSERT_TRUE(has(r, "\"ventilate\":true,\"humidify\":false"));
  r.advance_s(6);  // published: the same flags are no longer news
  r.b.on_sensor_reading(flagged(r.now(), 1, 0));
  r.settle();
  TEST_ASSERT_EQUAL(2, docs(r));
}

void test_demand_flags_survive_a_reconnect_and_leave_with_the_sensor() {
  Rig r;
  present(r);
  r.connect();
  r.b.on_sensor_reading(flagged(r.now(), 1, 1));
  r.settle();
  r.b.on_link(false);
  r.tx.clear();
  r.connect(true);
  TEST_ASSERT_TRUE(has(r, "\"ventilate\":true,\"humidify\":true"));
  r.b.on_sensor_present({false, SensorKind::Bme688});
  r.settle();
  TEST_ASSERT_FALSE(has(r, "ventilate"));
  TEST_ASSERT_FALSE(has(r, "humidify"));
}

void test_min_gap_delays_a_significant_change_to_5_s() {
  Rig r;
  run_with_first_reading(r);
  const size_t base = docs(r);
  r.advance_s(2);
  feed(r, 25.0f, 40.0f, 100000.0f);  // significant but only 2 s after
  TEST_ASSERT_EQUAL(base, docs(r));
  TEST_ASSERT_EQUAL_UINT64(5 * kSec, r.b.next_due_us());
  r.advance_s(2);
  r.settle();
  TEST_ASSERT_EQUAL(base, docs(r));
  r.advance_s(1);
  r.settle();
  TEST_ASSERT_EQUAL(base + 1, docs(r));
  TEST_ASSERT_TRUE(has(r, "\"temperature\":25.0"));
}

void test_a_flapping_value_publishes_at_most_every_5_s() {
  Rig r;
  run_with_first_reading(r);
  const size_t base = docs(r);
  for (int i = 1; i <= 60; ++i) {
    r.advance_s(1);
    feed(r, (i % 2) ? 30.0f : 20.0f, 40.0f, 100000.0f);
  }
  const size_t n = docs(r) - base;
  TEST_ASSERT_TRUE(n <= 12);
  TEST_ASSERT_TRUE(n >= 10);
}

void test_interval_comes_from_the_config_and_is_clamped() {
  struct Case {
    uint16_t cfg_s;
    uint64_t expect_s;
  };
  const Case cases[] = {{5, 10}, {10, 10}, {30, 30}, {300, 300}, {1000, 300}};
  for (const Case& c : cases) {
    Rig r;
    r.cfg.env_interval_s = c.cfg_s;
    r.b.configure(r.cfg);
    run_with_first_reading(r);
    const size_t base = docs(r);
    // Same values; deliver a fresh reading just before and at the interval.
    r.advance(c.expect_s * kSec - 1);
    feed(r, 22.0f, 40.0f, 100000.0f);
    TEST_ASSERT_EQUAL_MESSAGE(base, docs(r), "before the interval");
    r.advance(1);
    r.settle();
    TEST_ASSERT_EQUAL_MESSAGE(base + 1, docs(r), "at the interval");
  }
}

void test_a_stale_reading_is_never_republished() {
  Rig r;
  run_with_first_reading(r);
  const size_t base = docs(r);
  r.advance_s(600);
  r.settle();
  TEST_ASSERT_EQUAL(base, docs(r));
  TEST_ASSERT_TRUE(r.b.next_due_us() > r.now());  // nothing env pending
}

void test_estimates_appear_only_once_valid_and_trigger_a_publish() {
  Rig r;
  present(r);
  r.connect();
  r.b.on_sensor_reading(bsec_reading(r.now(), 1, 50.0f));
  r.settle();
  TEST_ASSERT_FALSE(has(r, "\"iaq\":50"));
  TEST_ASSERT_FALSE(has(r, "co2eq"));
  TEST_ASSERT_TRUE(has(r, "\"iaq_accuracy\":1"));
  TEST_ASSERT_TRUE(has(r, "\"gas_kohm\":150.0"));
  TEST_ASSERT_TRUE(has(r, "\"iaq\":false"));
  const size_t base = docs(r);
  r.advance_s(6);
  r.b.on_sensor_reading(bsec_reading(r.now(), 3, 50.0f));
  r.settle();
  TEST_ASSERT_EQUAL(base + 1, docs(r));  // accuracy/valid changed
  TEST_ASSERT_TRUE(has(r, "\"iaq\":50"));
  TEST_ASSERT_TRUE(has(r, "\"static_iaq\":52"));
  TEST_ASSERT_TRUE(has(r, "\"co2eq\":500"));
  TEST_ASSERT_TRUE(has(r, "\"bvoc\":0.5"));
  TEST_ASSERT_TRUE(has(r, "\"gas_pct\":70"));
  TEST_ASSERT_TRUE(has(r, "\"iaq_accuracy\":3"));
  TEST_ASSERT_TRUE(has(r, "\"valid\":{\"climate\":true,\"iaq\":true}"));
}

void test_pressure_sl_only_when_altitude_is_set() {
  Rig r;
  run_with_first_reading(r);
  TEST_ASSERT_FALSE(has(r, "pressure_sl"));

  Rig s;
  s.cfg.altitude_m = 100.0f;
  s.b.configure(s.cfg);
  run_with_first_reading(s, 22.0f, 40.0f, 100830.0f);
  TEST_ASSERT_TRUE(has(s, "\"pressure_sl\":1020.3"));
  TEST_ASSERT_TRUE(has(s, "\"pressure\":1008.3"));
}

void test_sensor_loss_publishes_one_document_then_offline() {
  Rig r;
  run_with_first_reading(r);  // seq 1
  const size_t base = docs(r);
  r.advance_s(10);
  r.b.on_sensor_present({false, SensorKind::Bme688});
  r.settle();
  TEST_ASSERT_EQUAL(base + 1, docs(r));
  TEST_ASSERT_EQUAL_STRING(
      R"({"schema":1,"seq":2,"valid":{"climate":false,"iaq":false}})",
      last_doc(r).c_str());
  TEST_ASSERT_TRUE(r.last("env/state")->retain);
  TEST_ASSERT_EQUAL_STRING("offline",
                           r.last("env/availability")->payload.c_str());
  TEST_ASSERT_TRUE(r.tx.last_op(r.topic("env/state")) <
                   r.tx.last_op(r.topic("env/availability")));
  // Once only.
  const size_t avail = r.count("env/availability");
  r.advance_s(300);
  r.b.on_sensor_present({false, SensorKind::Bme688});
  r.settle();
  TEST_ASSERT_EQUAL(base + 1, docs(r));
  TEST_ASSERT_EQUAL(avail, r.count("env/availability"));
}

void test_readings_are_dropped_while_the_sensor_is_absent() {
  Rig r;
  run_with_first_reading(r);
  r.b.on_sensor_present({false, SensorKind::Bme688});
  r.settle();
  const size_t base = docs(r);
  r.advance_s(60);
  feed(r, 22.0f, 40.0f, 100000.0f);
  TEST_ASSERT_EQUAL(base, docs(r));
}

void test_sensor_recovery_goes_online_and_resumes_with_a_fresh_reading() {
  Rig r;
  run_with_first_reading(r);
  r.b.on_sensor_present({false, SensorKind::Bme688});
  r.settle();
  r.advance_s(20);
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.settle();
  TEST_ASSERT_EQUAL_STRING("offline", r.last("env/availability")->payload.c_str());
  const size_t base = docs(r);
  feed(r, 22.0f, 40.0f, 100000.0f);
  TEST_ASSERT_EQUAL(base + 1, docs(r));
  TEST_ASSERT_EQUAL_STRING("online", r.last("env/availability")->payload.c_str());
  Doc d;
  const std::string doc_text = last_doc(r);
  TEST_ASSERT_TRUE(parse_into(d, doc_text));
  TEST_ASSERT_EQUAL(3, *d.root().get("seq").as_int64());  // 1, loss 2, now 3
}

void test_loss_and_recovery_before_a_tick_publishes_no_loss_document() {
  Rig r;
  run_with_first_reading(r);
  const size_t base = docs(r);
  r.b.on_sensor_present({false, SensorKind::Bme688});
  r.b.on_sensor_present({true, SensorKind::Bme688});
  r.settle();
  TEST_ASSERT_EQUAL(base, docs(r));  // no loss document, no new reading
}

void test_connect_without_a_sensor_says_offline_and_publishes_one_loss_doc() {
  Rig r;
  r.b.on_sensor_present({false, SensorKind::None});
  r.connect(true);
  TEST_ASSERT_EQUAL_STRING("offline", r.last("env/availability")->payload.c_str());
  TEST_ASSERT_EQUAL(1, docs(r));
  TEST_ASSERT_EQUAL_STRING(
      R"({"schema":1,"seq":1,"valid":{"climate":false,"iaq":false}})",
      last_doc(r).c_str());
}

void test_connect_before_the_sensor_is_known_is_offline_without_a_document() {
  Rig r;
  r.connect(true);
  TEST_ASSERT_EQUAL_STRING("offline", r.last("env/availability")->payload.c_str());
  TEST_ASSERT_EQUAL(0, docs(r));
}

void test_a_reading_alone_implies_the_sensor_is_present() {
  Rig r;
  r.connect();
  feed(r, 22.0f, 40.0f, 100000.0f);
  TEST_ASSERT_EQUAL(1, docs(r));
  TEST_ASSERT_EQUAL_STRING("online", r.last("env/availability")->payload.c_str());
}

void test_reconnect_republishes_availability_and_the_last_reading() {
  Rig r;
  run_with_first_reading(r);
  r.b.on_link(false);
  r.tx.clear();
  r.advance_s(5);
  r.connect(true);
  TEST_ASSERT_EQUAL(1, r.count("env/availability"));
  TEST_ASSERT_EQUAL_STRING("online", r.last("env/availability")->payload.c_str());
  TEST_ASSERT_EQUAL(1, docs(r));
  Doc d;
  const std::string doc_text = last_doc(r);
  TEST_ASSERT_TRUE(parse_into(d, doc_text));
  TEST_ASSERT_EQUAL(2, *d.root().get("seq").as_int64());  // seq survives
  TEST_ASSERT_TRUE(has(r, "\"temperature\":22.0"));
}

void test_readings_while_mqtt_is_down_are_published_on_connect() {
  Rig r;
  present(r);
  r.b.on_sensor_reading(reading(18.0f, 55.0f, 99000.0f, 1 * kSec));
  r.b.on_sensor_reading(reading(19.0f, 54.0f, 99000.0f, 4 * kSec));
  r.advance_s(5);
  r.connect(true);
  TEST_ASSERT_EQUAL(1, docs(r));
  TEST_ASSERT_TRUE(has(r, "\"temperature\":19.0"));
}

void test_failed_env_publish_is_retried_without_burning_seq_or_throttle() {
  Rig r;
  run_with_first_reading(r);
  r.tx.clear();
  r.advance_s(30);
  r.b.on_sensor_reading(reading(22.0f, 40.0f, 100000.0f, r.now()));
  r.tx.fail_all = true;
  r.tick();
  r.tick();
  TEST_ASSERT_EQUAL(0, docs(r));
  TEST_ASSERT_TRUE(r.b.stats().publish_failures >= 1);
  r.advance(kRetryGapUs);
  r.tx.fail_all = false;
  r.settle();
  TEST_ASSERT_EQUAL(1, docs(r));
  Doc d;
  const std::string doc_text = last_doc(r);
  TEST_ASSERT_TRUE(parse_into(d, doc_text));
  TEST_ASSERT_EQUAL(2, *d.root().get("seq").as_int64());  // no gap in seq
}

void test_failed_availability_blocks_the_document_until_it_is_out() {
  Rig r;
  r.connect();  // sensor not known yet: env/availability says offline
  r.tx.fail_topic = [&r](std::string_view t) {
    return t == r.topic("env/availability");
  };
  present(r);
  r.b.on_sensor_reading(reading(22.0f, 40.0f, 100000.0f, 0));
  r.tick();
  TEST_ASSERT_EQUAL(0, docs(r));  // availability first, then the document
  r.tx.fail_topic = nullptr;
  r.advance(kRetryGapUs);
  r.settle();
  TEST_ASSERT_EQUAL(1, docs(r));
  TEST_ASSERT_TRUE(r.tx.first_op(r.topic("env/availability")) <
                   r.tx.first_op(r.topic("env/state")));
}

void test_env_documents_stay_inside_the_budget_and_parse() {
  Rig r;
  r.cfg.altitude_m = 5000.0f;
  r.b.configure(r.cfg);
  present(r);
  r.connect();
  r.b.on_time_synced(4102444800ll, 0);
  r.advance_s(100000);
  r.b.on_sensor_reading(bsec_reading(r.now(), 3, 250.0f));
  r.settle();
  TEST_ASSERT_EQUAL(1, docs(r));
  TEST_ASSERT_TRUE(last_doc(r).size() <= 512);
  Doc d;
  const std::string doc_text = last_doc(r);
  TEST_ASSERT_TRUE(parse_into(d, doc_text));
  TEST_ASSERT_TRUE(d.root().get("ts").valid());
}

void test_nan_never_reaches_the_wire() {
  Rig r;
  present(r);
  r.connect();
  EnvReading e;  // all NaN
  e.at_us = 0;
  r.b.on_sensor_reading(e);
  r.settle();
  TEST_ASSERT_EQUAL(1, docs(r));
  TEST_ASSERT_EQUAL_STRING(
      R"({"schema":1,"seq":1,"uptime_s":0,"valid":{"climate":false,"iaq":false}})",
      last_doc(r).c_str());
}

}  // namespace

void run_env_tests() {
  RUN_TEST(test_availability_online_precedes_the_first_document);
  RUN_TEST(test_document_is_retained_qos0_and_versioned);
  RUN_TEST(test_unavailable_fields_are_omitted_never_null_or_nan);
  RUN_TEST(test_seq_increments_per_publish_and_starts_at_one);
  RUN_TEST(test_ts_only_after_time_sync_and_follows_the_measurement);
  RUN_TEST(test_ts_for_a_reading_measured_before_the_sync);
  RUN_TEST(test_readings_inside_the_deadband_wait_for_the_interval);
  RUN_TEST(test_deadband_thresholds_for_climate);
  RUN_TEST(test_deadband_for_iaq_and_gas);
  RUN_TEST(test_valid_iaq_is_omitted_on_builds_without_iaq);
  RUN_TEST(test_a_demand_flag_change_is_significant);
  RUN_TEST(test_a_demand_flag_change_waits_for_the_5_s_gap);
  RUN_TEST(test_demand_flags_survive_a_reconnect_and_leave_with_the_sensor);
  RUN_TEST(test_min_gap_delays_a_significant_change_to_5_s);
  RUN_TEST(test_a_flapping_value_publishes_at_most_every_5_s);
  RUN_TEST(test_interval_comes_from_the_config_and_is_clamped);
  RUN_TEST(test_a_stale_reading_is_never_republished);
  RUN_TEST(test_estimates_appear_only_once_valid_and_trigger_a_publish);
  RUN_TEST(test_pressure_sl_only_when_altitude_is_set);
  RUN_TEST(test_sensor_loss_publishes_one_document_then_offline);
  RUN_TEST(test_readings_are_dropped_while_the_sensor_is_absent);
  RUN_TEST(test_sensor_recovery_goes_online_and_resumes_with_a_fresh_reading);
  RUN_TEST(test_loss_and_recovery_before_a_tick_publishes_no_loss_document);
  RUN_TEST(test_connect_without_a_sensor_says_offline_and_publishes_one_loss_doc);
  RUN_TEST(test_connect_before_the_sensor_is_known_is_offline_without_a_document);
  RUN_TEST(test_a_reading_alone_implies_the_sensor_is_present);
  RUN_TEST(test_reconnect_republishes_availability_and_the_last_reading);
  RUN_TEST(test_readings_while_mqtt_is_down_are_published_on_connect);
  RUN_TEST(test_failed_env_publish_is_retried_without_burning_seq_or_throttle);
  RUN_TEST(test_failed_availability_blocks_the_document_until_it_is_out);
  RUN_TEST(test_env_documents_stay_inside_the_budget_and_parse);
  RUN_TEST(test_nan_never_reaches_the_wire);
}
