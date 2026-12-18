#include <unity.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "e4m/settings/blob.hpp"
#include "e4m/settings/group_auth.hpp"
#include "e4m/settings/group_env.hpp"
#include "e4m/settings/group_mqtt.hpp"
#include "e4m/settings/group_net.hpp"
#include "e4m/settings/group_store.hpp"
#include "e4m/settings/group_unit.hpp"
#include "e4m/sensors/demand.hpp"
#include "e4m/product_events.hpp"
#include "settings_fake_sink.hpp"
#include "settings_fake_store.hpp"

using namespace e4m::settings;
using e4m::fakes::FakeStore;
using e4m::fakes::RecordingSink;

namespace {

const DeviceContext kCtx{{0x24, 0x0A, 0xC4, 0x0A, 0xF1, 0xB2}};

template <class C>
Errors errs_of(const typename C::Value& cur, const typename C::Patch& p) {
  Errors e;
  C::validate(cur, p, e);
  return e;
}

template <class C>
Errors errs_of(const typename C::Patch& p) {
  return errs_of<C>(C::defaults(kCtx), p);
}

void expect_ok(const Errors& e, const char* what) {
  char msg[96];
  std::snprintf(msg, sizeof msg, "%s: expected ok, got %zu error(s)", what,
                e.size());
  TEST_ASSERT_TRUE_MESSAGE(e.empty(), msg);
}

void expect_one(const Errors& e, const char* field, ErrorCode code,
                const char* what) {
  char msg[96];
  std::snprintf(msg, sizeof msg, "%s: expected exactly %s/%s (got %zu)", what,
                field, to_string(code), e.size());
  TEST_ASSERT_TRUE_MESSAGE(e.size() == 1 && e.has(field, code), msg);
}

std::string rep(size_t n, char c = 'a') { return std::string(n, c); }

// Integer field: below/above the range is Range, the bounds themselves pass.
template <class C, class Mk>
void int_bounds(const char* field, int32_t lo, int32_t hi, Mk mk) {
  expect_ok(errs_of<C>(mk(lo)), field);
  expect_ok(errs_of<C>(mk(hi)), field);
  for (int32_t bad : {lo - 1, hi + 1, std::numeric_limits<int32_t>::min(),
                      std::numeric_limits<int32_t>::max(), hi + 65536,
                      lo + 65536, hi + 256}) {
    expect_one(errs_of<C>(mk(bad)), field, ErrorCode::Range, field);
  }
}

struct Rig {
  FakeStore store;
  RecordingSink sink;
};

}  // namespace

// ---------------------------------------------------------------- unit -----

static void test_unit_defaults() {
  const UnitSettings d = UnitCodec::defaults(kCtx);
  TEST_ASSERT_FALSE(d.display_f);
  TEST_ASSERT_EQUAL_UINT8(16, d.min_c);
  TEST_ASSERT_EQUAL_UINT8(31, d.max_c);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Step::Whole),
                        static_cast<int>(d.step));
  TEST_ASSERT_TRUE(d.heat_supported);
  TEST_ASSERT_TRUE(d.led_enabled);
  TEST_ASSERT_EQUAL_UINT16(300, d.remote_temp_timeout_s);
}

static void test_unit_numeric_bounds() {
  int_bounds<UnitCodec>("min_c", 16, 31, [](int32_t v) {
    UnitPatch p;
    p.min_c = v;
    return p;
  });
  int_bounds<UnitCodec>("max_c", 16, 31, [](int32_t v) {
    UnitPatch p;
    p.max_c = v;
    return p;
  });
  int_bounds<UnitCodec>("remote_temp_timeout_s", 30, 3600, [](int32_t v) {
    UnitPatch p;
    p.remote_temp_timeout_s = v;
    return p;
  });
}

static void test_unit_step_accepts_only_one_and_half() {
  for (float ok : {1.0f, 0.5f}) {
    UnitPatch p;
    p.step = ok;
    expect_ok(errs_of<UnitCodec>(p), "step");
  }
  const float inf = std::numeric_limits<float>::infinity();
  for (float bad : {0.0f, 0.25f, 0.75f, 1.5f, 2.0f, -1.0f, -0.5f, 0.4999f,
                    1.0001f, e4m::kNaN, inf, -inf}) {
    UnitPatch p;
    p.step = bad;
    expect_one(errs_of<UnitCodec>(p), "step", ErrorCode::Range, "step");
  }
}

static void test_unit_cross_min_max() {
  UnitPatch both;
  both.min_c = 25;
  both.max_c = 20;
  expect_one(errs_of<UnitCodec>(both), "max_c", ErrorCode::Cross, "both");

  UnitPatch eq;
  eq.min_c = 22;
  eq.max_c = 22;
  expect_ok(errs_of<UnitCodec>(eq), "equal");

  UnitSettings cur;
  cur.min_c = 18;
  cur.max_c = 24;
  UnitPatch only_min;
  only_min.min_c = 25;  // current max is 24
  expect_one(errs_of<UnitCodec>(cur, only_min), "min_c", ErrorCode::Cross,
             "only min");
  UnitPatch only_max;
  only_max.max_c = 17;  // current min is 18
  expect_one(errs_of<UnitCodec>(cur, only_max), "max_c", ErrorCode::Cross,
             "only max");

  UnitPatch move_both;  // only consistent together
  move_both.min_c = 28;
  move_both.max_c = 30;
  expect_ok(errs_of<UnitCodec>(cur, move_both), "move both");
}

static void test_unit_out_of_range_reports_range_not_cross() {
  UnitPatch p;
  p.min_c = 5;
  p.max_c = 40;
  const Errors e = errs_of<UnitCodec>(p);
  TEST_ASSERT_EQUAL_UINT(2, e.size());
  TEST_ASSERT_TRUE(e.has("min_c", ErrorCode::Range));
  TEST_ASSERT_TRUE(e.has("max_c", ErrorCode::Range));
}

static void test_unit_apply_is_partial_and_keeps_the_rest() {
  UnitSettings cur;
  cur.led_enabled = false;
  UnitPatch p;
  p.step = 0.5f;
  p.heat_supported = false;
  const UnitSettings v = UnitCodec::apply(cur, p);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Step::Half), static_cast<int>(v.step));
  TEST_ASSERT_FALSE(v.heat_supported);
  TEST_ASSERT_FALSE(v.led_enabled);
  TEST_ASSERT_EQUAL_UINT8(16, v.min_c);
}

static void test_limits_from_unit() {
  e4m::Limits l = limits_from(UnitSettings{});
  TEST_ASSERT_EQUAL_UINT8(16, l.min_c);
  TEST_ASSERT_EQUAL_UINT8(31, l.max_c);
  TEST_ASSERT_EQUAL_FLOAT(1.0f, l.step);
  TEST_ASSERT_TRUE(l.heat_supported);
  TEST_ASSERT_FALSE(l.extended);

  UnitSettings s;
  s.min_c = 20;
  s.max_c = 26;
  s.step = Step::Half;
  s.heat_supported = false;
  l = limits_from(s);
  TEST_ASSERT_EQUAL_UINT8(20, l.min_c);
  TEST_ASSERT_EQUAL_UINT8(26, l.max_c);
  TEST_ASSERT_EQUAL_FLOAT(0.5f, l.step);
  TEST_ASSERT_FALSE(l.heat_supported);
  TEST_ASSERT_FALSE(l.extended);
}

// ----------------------------------------------------------------- env -----

static void test_env_defaults() {
  const EnvSettings d = EnvCodec::defaults(kCtx);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, d.temp_offset_c);
  TEST_ASSERT_EQUAL_INT16(0, d.altitude_m);
  TEST_ASSERT_EQUAL_UINT16(150, d.vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(100, d.vent_iaq_off);
  TEST_ASSERT_EQUAL_UINT8(60, d.vent_rh_on);
  TEST_ASSERT_EQUAL_UINT8(53, d.vent_rh_off);
  TEST_ASSERT_EQUAL_UINT8(37, d.humid_rh_on);
  TEST_ASSERT_EQUAL_UINT8(44, d.humid_rh_off);
  TEST_ASSERT_EQUAL_UINT16(900, d.demand_dwell_s);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(e4m::OutdoorSource::None),
                          static_cast<uint8_t>(d.out_src));
  TEST_ASSERT_TRUE(d.out_topic.empty());
  TEST_ASSERT_TRUE(d.out_url.empty());
  TEST_ASSERT_EQUAL_STRING(".temperature", d.out_path.c_str());
  TEST_ASSERT_EQUAL_UINT16(10, d.out_poll_min);
  TEST_ASSERT_EQUAL_UINT16(120, d.out_max_age_min);
  TEST_ASSERT_EQUAL_UINT8(70, d.wall_factor_pct);
  TEST_ASSERT_FALSE(d.season_on);
  TEST_ASSERT_EQUAL_UINT8(11, d.winter_from);
  TEST_ASSERT_EQUAL_UINT8(3, d.winter_to);
}

// The sensors core carries its own copy of the same defaults.
static void test_env_demand_defaults_match_the_sensors_core() {
  const EnvSettings s;
  const e4m::sensors::DemandThresholds t;
  TEST_ASSERT_EQUAL_UINT16(t.vent_iaq_on, s.vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(t.vent_iaq_off, s.vent_iaq_off);
  TEST_ASSERT_EQUAL_UINT8(t.vent_rh_on, s.vent_rh_on);
  TEST_ASSERT_EQUAL_UINT8(t.vent_rh_off, s.vent_rh_off);
  TEST_ASSERT_EQUAL_UINT8(t.humid_rh_on, s.humid_rh_on);
  TEST_ASSERT_EQUAL_UINT8(t.humid_rh_off, s.humid_rh_off);
  TEST_ASSERT_EQUAL_UINT16(t.dwell_s, s.demand_dwell_s);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(t.out_src),
                          static_cast<uint8_t>(s.out_src));
  TEST_ASSERT_EQUAL_UINT8(t.wall_factor_pct, s.wall_factor_pct);
  TEST_ASSERT_EQUAL_UINT32(t.out_max_age_s, s.out_max_age_min * 60u);
  TEST_ASSERT_EQUAL(t.season_on, s.season_on);
  TEST_ASSERT_EQUAL_UINT8(t.winter_from, s.winter_from);
  TEST_ASSERT_EQUAL_UINT8(t.winter_to, s.winter_to);
}

// main/ hands the thresholds to the sensors task through this mapping.
static void test_env_demand_thresholds_map_field_by_field() {
  EnvSettings s;
  s.vent_iaq_on = 201;
  s.vent_iaq_off = 202;
  s.vent_rh_on = 71;
  s.vent_rh_off = 72;
  s.humid_rh_on = 21;
  s.humid_rh_off = 22;
  s.demand_dwell_s = 1234;
  s.out_src = e4m::OutdoorSource::Rest;
  s.wall_factor_pct = 81;
  s.out_max_age_min = 45;
  s.season_on = true;
  s.winter_from = 5;
  s.winter_to = 9;
  const e4m::sensors::DemandThresholds t = e4m::sensors::demand_from(s);
  TEST_ASSERT_EQUAL_UINT16(201, t.vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(202, t.vent_iaq_off);
  TEST_ASSERT_EQUAL_UINT8(71, t.vent_rh_on);
  TEST_ASSERT_EQUAL_UINT8(72, t.vent_rh_off);
  TEST_ASSERT_EQUAL_UINT8(21, t.humid_rh_on);
  TEST_ASSERT_EQUAL_UINT8(22, t.humid_rh_off);
  TEST_ASSERT_EQUAL_UINT16(1234, t.dwell_s);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(e4m::OutdoorSource::Rest),
                          static_cast<uint8_t>(t.out_src));
  TEST_ASSERT_EQUAL_UINT8(81, t.wall_factor_pct);
  TEST_ASSERT_EQUAL_UINT32(45 * 60, t.out_max_age_s);
  TEST_ASSERT_TRUE(t.season_on);
  TEST_ASSERT_EQUAL_UINT8(5, t.winter_from);
  TEST_ASSERT_EQUAL_UINT8(9, t.winter_to);
}

using EnvField = std::optional<int32_t> EnvPatch::*;

// `partner` keeps the pair ordered, so only the range rule can fire.
static void env_bounds(const char* name, EnvField field, int32_t lo,
                       int32_t hi, EnvField partner = nullptr,
                       int32_t partner_at_lo = 0, int32_t partner_at_hi = 0) {
  const auto mk = [&](int32_t v, int32_t other) {
    EnvPatch p;
    p.*field = v;
    if (partner != nullptr) p.*partner = other;
    return p;
  };
  expect_ok(errs_of<EnvCodec>(mk(lo, partner_at_lo)), name);
  expect_ok(errs_of<EnvCodec>(mk(hi, partner_at_hi)), name);
  for (int32_t bad : {lo - 1, std::numeric_limits<int32_t>::min()}) {
    expect_one(errs_of<EnvCodec>(mk(bad, partner_at_lo)), name,
               ErrorCode::Range, name);
  }
  for (int32_t bad : {hi + 1, hi + 256, hi + 65536, lo + 65536,
                      std::numeric_limits<int32_t>::max()}) {
    expect_one(errs_of<EnvCodec>(mk(bad, partner_at_hi)), name,
               ErrorCode::Range, name);
  }
}

static void test_env_demand_bounds() {
  env_bounds("vent_iaq_on", &EnvPatch::vent_iaq_on, 50, 400,
             &EnvPatch::vent_iaq_off, 25, 100);
  env_bounds("vent_iaq_off", &EnvPatch::vent_iaq_off, 25, 350,
             &EnvPatch::vent_iaq_on, 150, 400);
  env_bounds("vent_rh_on", &EnvPatch::vent_rh_on, 50, 90,
             &EnvPatch::vent_rh_off, 40, 60);
  env_bounds("vent_rh_off", &EnvPatch::vent_rh_off, 40, 85,
             &EnvPatch::vent_rh_on, 65, 90);
  env_bounds("humid_rh_on", &EnvPatch::humid_rh_on, 15, 50,
             &EnvPatch::humid_rh_off, 40, 60);
  env_bounds("humid_rh_off", &EnvPatch::humid_rh_off, 20, 60,
             &EnvPatch::humid_rh_on, 15, 35);
  env_bounds("demand_dwell_s", &EnvPatch::demand_dwell_s, 0, 3600);
}

static void test_env_demand_cross_rules() {
  struct Row {
    EnvField a;
    int32_t av;
    EnvField b;  // nullptr: single-field patch
    int32_t bv;
    const char* bad;  // nullptr: accepted
  };
  const EnvField iq_on = &EnvPatch::vent_iaq_on;
  const EnvField iq_off = &EnvPatch::vent_iaq_off;
  const EnvField rh_on = &EnvPatch::vent_rh_on;
  const EnvField rh_off = &EnvPatch::vent_rh_off;
  const EnvField hu_on = &EnvPatch::humid_rh_on;
  const EnvField hu_off = &EnvPatch::humid_rh_off;
  // Against the defaults 150/100, 60/53, 37/44.
  const Row rows[] = {
      {iq_on, 101, nullptr, 0, nullptr},
      {iq_on, 100, nullptr, 0, "vent_iaq_on"},
      {iq_on, 50, nullptr, 0, "vent_iaq_on"},
      {iq_off, 149, nullptr, 0, nullptr},
      {iq_off, 150, nullptr, 0, "vent_iaq_off"},
      {iq_off, 350, nullptr, 0, "vent_iaq_off"},
      {iq_on, 300, iq_off, 299, nullptr},
      {iq_on, 120, iq_off, 120, "vent_iaq_off"},
      {iq_on, 120, iq_off, 130, "vent_iaq_off"},
      {rh_on, 54, nullptr, 0, nullptr},
      {rh_on, 53, nullptr, 0, "vent_rh_on"},
      {rh_off, 59, nullptr, 0, nullptr},
      {rh_off, 60, nullptr, 0, "vent_rh_off"},
      {rh_on, 90, rh_off, 85, nullptr},
      {rh_on, 70, rh_off, 70, "vent_rh_off"},
      {hu_on, 43, nullptr, 0, nullptr},
      {hu_on, 44, nullptr, 0, "humid_rh_on"},
      {hu_off, 38, nullptr, 0, nullptr},
      {hu_off, 37, nullptr, 0, "humid_rh_off"},
      {hu_on, 50, hu_off, 51, nullptr},
      {hu_on, 45, hu_off, 45, "humid_rh_off"},
      {hu_on, 45, hu_off, 44, "humid_rh_off"},
  };
  for (const Row& row : rows) {
    EnvPatch p;
    p.*row.a = row.av;
    if (row.b != nullptr) p.*row.b = row.bv;
    char what[64];
    std::snprintf(what, sizeof what, "%d/%d", static_cast<int>(row.av),
                  static_cast<int>(row.bv));
    if (row.bad == nullptr) {
      expect_ok(errs_of<EnvCodec>(p), what);
    } else {
      expect_one(errs_of<EnvCodec>(p), row.bad, ErrorCode::Cross, what);
    }
  }
}

static void test_env_cross_rules_use_the_current_values() {
  EnvSettings cur;
  cur.vent_iaq_on = 300;
  cur.vent_iaq_off = 250;
  EnvPatch p;
  p.vent_iaq_off = 299;
  expect_ok(errs_of<EnvCodec>(cur, p), "below the current on");
  p.vent_iaq_off.reset();
  p.vent_iaq_on = 150;  // fine against the defaults, not against 250
  expect_one(errs_of<EnvCodec>(cur, p), "vent_iaq_on", ErrorCode::Cross, "on");
}

static void test_env_reports_every_broken_rule_and_stores_nothing() {
  Rig r;
  GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
  g.load();
  EnvPatch p;
  p.temp_offset_c = 1.0f;  // valid, must not be applied either
  p.vent_iaq_on = 60;      // cross with the current off 100
  p.vent_rh_off = 86;      // range
  p.humid_rh_off = 30;     // cross with the current on 37
  const Result res = g.update(p);
  TEST_ASSERT_TRUE(res.status == Status::Invalid);
  TEST_ASSERT_EQUAL_UINT(3, res.errors.size());
  TEST_ASSERT_TRUE(res.errors.has("vent_iaq_on", ErrorCode::Cross));
  TEST_ASSERT_TRUE(res.errors.has("vent_rh_off", ErrorCode::Range));
  TEST_ASSERT_TRUE(res.errors.has("humid_rh_off", ErrorCode::Cross));
  TEST_ASSERT_TRUE(g.get() == EnvSettings{});
  TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());
}

static EnvPatch full_demand_patch() {
  EnvPatch p;
  p.temp_offset_c = -1.5f;
  p.altitude_m = 420;
  p.vent_iaq_on = 400;
  p.vent_iaq_off = 350;
  p.vent_rh_on = 90;
  p.vent_rh_off = 85;
  p.humid_rh_on = 15;
  p.humid_rh_off = 20;
  p.demand_dwell_s = 3600;
  return p;
}

static std::vector<uint8_t> env_blob(std::vector<uint8_t> body) {
  const size_t n = body.size();
  body.resize(n + 4);
  seal_blob(body.data(), n, body.size());
  return body;
}

// Version 3 layout: the version 2 fields (i16 tenths, i16 alt, u16 u16,
// 4 x u8, u16), then u8 source, three length-prefixed strings, u16 poll,
// u16 max age, u8 wall factor, bool season, u8 from, u8 to; little endian.
static EnvPatch outdoor_patch() {
  EnvPatch p;
  p.out_src = 2;
  p.out_url = "https://api.example.org/v1?current=t";
  p.out_path = ".current.t";
  p.out_poll_min = 15;
  return p;
}

static void test_env_stored_layout_version_4() {
  Rig r;
  GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
  g.load();
  EnvPatch p = full_demand_patch();
  p.out_src = 1;
  p.out_topic = "out/t";
  p.out_url = "http://h/x";
  p.out_path = ".a.b";
  p.out_poll_min = 1440;
  p.out_max_age_min = 600;
  p.wall_factor_pct = 95;
  p.season_on = true;
  p.winter_from = 12;
  p.winter_to = 2;
  p.interval_s = 300;
  TEST_ASSERT_TRUE(g.update(p).changed);
  const uint8_t body[] = {
      4,    0xF1, 0xFF, 0xA4, 0x01, 0x90, 0x01, 0x5E, 0x01, 90,   85,
      15,   20,   0x10, 0x0E, 1,    5,    'o',  'u',  't',  '/',  't',
      10,   'h',  't',  't',  'p',  ':',  '/',  '/',  'h',  '/',  'x',
      4,    '.',  'a',  '.',  'b',  0xA0, 0x05, 0x58, 0x02, 95,   1,
      12,   2,    0x2C, 0x01};
  const std::vector<uint8_t> raw = r.store.raw("env");
  TEST_ASSERT_EQUAL_UINT(sizeof body + 4, raw.size());
  TEST_ASSERT_EQUAL_UINT8_ARRAY(body, raw.data(), sizeof body);

  GroupStore<EnvCodec> again(r.store, &r.sink, kCtx);
  TEST_ASSERT_TRUE(again.load() == LoadStatus::Ok);
  TEST_ASSERT_TRUE(again.get() == g.get());
  TEST_ASSERT_EQUAL_UINT16(400, again.get().vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(3600, again.get().demand_dwell_s);
  TEST_ASSERT_EQUAL_STRING("out/t", again.get().out_topic.c_str());
  TEST_ASSERT_EQUAL_STRING("http://h/x", again.get().out_url.c_str());
  TEST_ASSERT_EQUAL_STRING(".a.b", again.get().out_path.c_str());
  TEST_ASSERT_EQUAL_UINT16(1440, again.get().out_poll_min);
  TEST_ASSERT_EQUAL_UINT16(600, again.get().out_max_age_min);
  TEST_ASSERT_EQUAL_UINT8(95, again.get().wall_factor_pct);
  TEST_ASSERT_TRUE(again.get().season_on);
  TEST_ASSERT_EQUAL_UINT8(12, again.get().winter_from);
  TEST_ASSERT_EQUAL_UINT8(2, again.get().winter_to);
  TEST_ASSERT_EQUAL_UINT16(300, again.get().interval_s);
}

// What the version 3 firmware wrote: the interval was in the mqtt record.
static void test_env_version_3_blobs_load_with_the_default_interval() {
  Rig r;
  EnvPatch p = outdoor_patch();
  GroupStore<EnvCodec> now(r.store, &r.sink, kCtx);
  now.load();
  TEST_ASSERT_TRUE(now.update(p).changed);
  std::vector<uint8_t> v3 = r.store.raw("env");
  v3.resize(v3.size() - 6);  // checksum and interval
  v3[0] = 3;
  r.store.put_raw("env", env_blob(v3));
  GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
  TEST_ASSERT_TRUE(g.load() == LoadStatus::Ok);
  TEST_ASSERT_EQUAL_UINT16(30, g.get().interval_s);
  EnvPatch q;
  q.interval_s = 45;
  TEST_ASSERT_TRUE(g.update(q).changed);
  TEST_ASSERT_EQUAL_UINT8(4, r.store.raw("env")[0]);
  TEST_ASSERT_EQUAL_UINT16(45, g.get().interval_s);
}

static void test_env_interval_bounds() {
  int_bounds<EnvCodec>("interval_s", 10, 300, [](int32_t v) {
    EnvPatch p;
    p.interval_s = v;
    return p;
  });
}

// What the version 2 firmware wrote (demand thresholds, no outdoor input).
static void test_env_version_2_blobs_load_with_the_outdoor_defaults() {
  Rig r;
  const std::vector<uint8_t> v2 = {2,  0xF1, 0xFF, 0xA4, 0x01, 0x90, 0x01, 0x5E,
                                   0x01, 90, 85,   15,   20,   0x10, 0x0E};
  r.store.put_raw("env", env_blob(v2));
  GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
  TEST_ASSERT_TRUE(g.load() == LoadStatus::Ok);
  TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());
  TEST_ASSERT_EQUAL_UINT16(400, g.get().vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(3600, g.get().demand_dwell_s);
  TEST_ASSERT_EQUAL_UINT8(0, static_cast<uint8_t>(g.get().out_src));
  TEST_ASSERT_EQUAL_STRING(".temperature", g.get().out_path.c_str());
  TEST_ASSERT_FALSE(g.get().season_on);
  // The next change rewrites it as version 4 and keeps everything.
  EnvPatch p = outdoor_patch();
  TEST_ASSERT_TRUE(g.update(p).changed);
  TEST_ASSERT_EQUAL_UINT8(4, r.store.raw("env")[0]);
  GroupStore<EnvCodec> again(r.store, &r.sink, kCtx);
  TEST_ASSERT_TRUE(again.load() == LoadStatus::Ok);
  TEST_ASSERT_TRUE(again.get() == g.get());
  TEST_ASSERT_EQUAL_UINT16(400, again.get().vent_iaq_on);
}

// Blobs as written by the version 1 firmware (bytes captured from it).
static void test_env_version_1_blobs_still_load() {
  struct Row {
    std::vector<uint8_t> blob;
    float offset;
    int16_t altitude;
  };
  const Row rows[] = {
      {{0x01, 0xF1, 0xFF, 0xA4, 0x01, 0xF9, 0xD2, 0x6C, 0xC6}, -1.5f, 420},
      {{0x01, 0x64, 0x00, 0x0C, 0xFE, 0xEE, 0x2E, 0xB6, 0xB9}, 10.0f, -500},
  };
  for (const Row& row : rows) {
    Rig r;
    r.store.put_raw("env", row.blob);
    GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
    TEST_ASSERT_TRUE(g.load() == LoadStatus::Ok);
    TEST_ASSERT_FALSE(g.read_only());
    EnvSettings want;
    want.temp_offset_c = row.offset;
    want.altitude_m = row.altitude;
    TEST_ASSERT_TRUE(g.get() == want);
    TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());  // lazy migration

    // The next change rewrites it as version 4 without losing anything.
    EnvPatch p;
    p.demand_dwell_s = 60;
    TEST_ASSERT_TRUE(g.update(p).changed);
    TEST_ASSERT_EQUAL_UINT8(4, r.store.raw("env")[0]);
    GroupStore<EnvCodec> again(r.store, &r.sink, kCtx);
    TEST_ASSERT_TRUE(again.load() == LoadStatus::Ok);
    want.demand_dwell_s = 60;
    TEST_ASSERT_TRUE(again.get() == want);
  }
}

static void test_env_malformed_or_inconsistent_blobs_fall_back() {
  const std::vector<uint8_t> good = {2,    0, 0,  0,  0,  150, 0,    100,
                                     0,    60, 53, 37, 44, 0x84, 0x03};
  struct Row {
    const char* what;
    std::vector<uint8_t> body;
  };
  std::vector<Row> rows = {
      {"v1 payload tagged v2", {2, 0, 0, 0, 0}},
      {"v2 payload tagged v1", good},
      {"truncated", {good.begin(), good.end() - 1}},
      {"v1 offset out of range", {1, 0x65, 0, 0, 0}},
      {"v1 trailing byte", {1, 0, 0, 0, 0, 0}},
  };
  rows[1].body[0] = 1;
  std::vector<uint8_t> crossed = good;
  crossed[7] = 150;  // iaq off == on
  rows.push_back({"iaq order", crossed});
  crossed = good;
  crossed[10] = 66;  // rh off above on
  rows.push_back({"rh order", crossed});
  crossed = good;
  crossed[12] = 37;  // humid off == on
  rows.push_back({"humid order", crossed});
  crossed = good;
  crossed[14] = 0x20;  // dwell 8324 s
  rows.push_back({"dwell range", crossed});

  Rig r;
  r.store.put_raw("env", env_blob(good));
  GroupStore<EnvCodec> ok(r.store, &r.sink, kCtx);
  TEST_ASSERT_TRUE(ok.load() == LoadStatus::Ok);
  TEST_ASSERT_TRUE(ok.get() == EnvSettings{});
  for (const Row& row : rows) {
    r.store.put_raw("env", env_blob(row.body));
    GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
    TEST_ASSERT_TRUE_MESSAGE(g.load() == LoadStatus::BadPayload, row.what);
    TEST_ASSERT_TRUE(g.get() == EnvSettings{});
    TEST_ASSERT_FALSE(g.read_only());
  }
}

static void test_env_outdoor_bounds() {
  env_bounds("out_poll_min", &EnvPatch::out_poll_min, 1, 1440);
  env_bounds("out_max_age_min", &EnvPatch::out_max_age_min, 0, 1440);
  env_bounds("wall_factor_pct", &EnvPatch::wall_factor_pct, 50, 95);
  env_bounds("winter_from", &EnvPatch::winter_from, 1, 12);
  env_bounds("winter_to", &EnvPatch::winter_to, 1, 12);
}

static void test_env_source_values() {
  EnvPatch none;
  none.out_src = 0;
  expect_ok(errs_of<EnvCodec>(none), "none");
  EnvPatch mqtt;
  mqtt.out_src = 1;
  mqtt.out_topic = "a/b";
  expect_ok(errs_of<EnvCodec>(mqtt), "mqtt");
  EnvPatch rest = outdoor_patch();
  expect_ok(errs_of<EnvCodec>(rest), "rest");
  for (int32_t bad : {-1, 3, 256, std::numeric_limits<int32_t>::min(),
                      std::numeric_limits<int32_t>::max()}) {
    EnvPatch p;
    p.out_src = bad;
    expect_one(errs_of<EnvCodec>(p), "out_src", ErrorCode::Range, "source");
  }
}

static void test_env_a_source_needs_what_it_reads_from() {
  EnvPatch mqtt;
  mqtt.out_src = 1;
  expect_one(errs_of<EnvCodec>(mqtt), "out_topic", ErrorCode::Required,
             "mqtt without topic");
  EnvPatch rest;
  rest.out_src = 2;
  expect_one(errs_of<EnvCodec>(rest), "out_url", ErrorCode::Required,
             "rest without url");
  // The URL does not help MQTT and the topic does not help REST.
  mqtt.out_url = "http://h/x";
  expect_one(errs_of<EnvCodec>(mqtt), "out_topic", ErrorCode::Required,
             "mqtt with url");
  rest.out_topic = "a/b";
  expect_one(errs_of<EnvCodec>(rest), "out_url", ErrorCode::Required,
             "rest with topic");

  // The current value counts, and emptying it while in use is refused.
  EnvSettings cur;
  cur.out_src = e4m::OutdoorSource::Mqtt;
  cur.out_topic.set("a/b");
  EnvPatch keep;
  keep.out_poll_min = 5;
  expect_ok(errs_of<EnvCodec>(cur, keep), "unrelated change");
  EnvPatch empty_topic;
  empty_topic.out_topic = "";
  expect_one(errs_of<EnvCodec>(cur, empty_topic), "out_topic",
             ErrorCode::Required, "topic emptied");
  EnvPatch to_none;
  to_none.out_src = 0;
  to_none.out_topic = "";
  expect_ok(errs_of<EnvCodec>(cur, to_none), "switched off first");
  EnvPatch to_rest;
  to_rest.out_src = 2;
  expect_one(errs_of<EnvCodec>(cur, to_rest), "out_url", ErrorCode::Required,
             "switch without url");
  // Unused fields may stay empty while the source is none.
  EnvPatch idle;
  idle.out_topic = "";
  idle.out_url = "";
  expect_ok(errs_of<EnvCodec>(idle), "idle");
}

static void test_env_outdoor_text_bounds() {
  const std::string topic64 = rep(64), topic65 = rep(65);
  const std::string url192 = "https://" + rep(184), url193 = "https://" + rep(185);
  const std::string path32 = rep(32), path33 = rep(33);
  EnvPatch p;
  p.out_topic = topic64;
  p.out_url = url192;
  p.out_path = path32;
  expect_ok(errs_of<EnvCodec>(p), "at the limits");
  EnvPatch q;
  q.out_topic = topic65;
  q.out_url = url193;
  q.out_path = path33;
  const Errors e = errs_of<EnvCodec>(q);
  TEST_ASSERT_EQUAL_UINT(3, e.size());
  TEST_ASSERT_TRUE(e.has("out_topic", ErrorCode::Length));
  TEST_ASSERT_TRUE(e.has("out_url", ErrorCode::Length));
  TEST_ASSERT_TRUE(e.has("out_path", ErrorCode::Length));

  EnvPatch f;
  f.out_topic = "a/+";
  f.out_url = "ftp://h";
  f.out_path = ".a[";
  const Errors fe = errs_of<EnvCodec>(f);
  TEST_ASSERT_EQUAL_UINT(3, fe.size());
  TEST_ASSERT_TRUE(fe.has("out_topic", ErrorCode::Format));
  TEST_ASSERT_TRUE(fe.has("out_url", ErrorCode::Format));
  TEST_ASSERT_TRUE(fe.has("out_path", ErrorCode::Format));

  EnvPatch bare;  // an empty path means a bare number
  bare.out_path = "";
  expect_ok(errs_of<EnvCodec>(bare), "empty path");
}

static void test_env_outdoor_round_trip() {
  Rig r;
  GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
  g.load();
  EnvPatch p = outdoor_patch();
  p.out_max_age_min = 0;
  p.wall_factor_pct = 60;
  p.season_on = true;
  p.winter_from = 5;
  p.winter_to = 9;
  TEST_ASSERT_TRUE(g.update(p).ok());
  GroupStore<EnvCodec> again(r.store, &r.sink, kCtx);
  TEST_ASSERT_TRUE(again.load() == LoadStatus::Ok);
  TEST_ASSERT_TRUE(again.get() == g.get());
  TEST_ASSERT_EQUAL_STRING("https://api.example.org/v1?current=t",
                           again.get().out_url.c_str());
  TEST_ASSERT_EQUAL_STRING(".current.t", again.get().out_path.c_str());
  // Public view = the values: no secrets in this group.
  TEST_ASSERT_TRUE(EnvCodec::public_view(again.get()) == again.get());
}

static void test_env_a_refused_outdoor_patch_stores_nothing() {
  Rig r;
  GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
  g.load();
  EnvPatch p;
  p.out_src = 1;  // topic missing
  p.out_path = ".a[";
  p.wall_factor_pct = 49;
  const Result res = g.update(p);
  TEST_ASSERT_TRUE(res.status == Status::Invalid);
  TEST_ASSERT_EQUAL_UINT(3, res.errors.size());
  TEST_ASSERT_TRUE(g.get() == EnvSettings{});
  TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());
}

// A body (version byte first) that is the default version 3 state, with one
// byte changed per row.
static void test_env_malformed_version_3_blobs_fall_back() {
  const std::vector<uint8_t> v3 = {
      3,   0,    0,   0,    0,    150, 0,   100,  0,    60,  53,  37, 44,
      0x84, 0x03, 0,   0,    0,    12,  '.', 't',  'e',  'm',  'p', 'e',
      'r', 'a',  't', 'u',  'r',  'e', 10,  0,    120,  0,   70,  0,  11, 3};
  struct Row {
    const char* what;
    std::vector<uint8_t> body;
  };
  std::vector<Row> rows;
  const auto with = [&](const char* what, size_t at, uint8_t value) {
    std::vector<uint8_t> b = v3;
    b[at] = value;
    rows.push_back({what, b});
  };
  with("source 3", 15, 3);
  with("source 1 without topic", 15, 1);
  with("source 2 without url", 15, 2);
  with("poll 0", 31, 0);
  with("wall factor 49", 35, 49);
  with("season flag 2", 36, 2);
  with("from 0", 37, 0);
  with("to 13", 38, 13);
  rows.push_back({"truncated", {v3.begin(), v3.end() - 1}});
  std::vector<uint8_t> trailing = v3;
  trailing.push_back(0);
  rows.push_back({"trailing byte", trailing});
  std::vector<uint8_t> bad_path = v3;
  bad_path[19] = '[';  // ".temperature" -> "[temperature": not a path
  rows.push_back({"bad path", bad_path});

  Rig r;
  r.store.put_raw("env", env_blob(v3));
  GroupStore<EnvCodec> ok(r.store, &r.sink, kCtx);
  TEST_ASSERT_TRUE(ok.load() == LoadStatus::Ok);
  TEST_ASSERT_TRUE(ok.get() == EnvSettings{});
  for (const Row& row : rows) {
    r.store.put_raw("env", env_blob(row.body));
    GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
    TEST_ASSERT_TRUE_MESSAGE(g.load() == LoadStatus::BadPayload, row.what);
    TEST_ASSERT_TRUE(g.get() == EnvSettings{});
  }
}

static void test_env_altitude_bounds() {
  int_bounds<EnvCodec>("altitude_m", -500, 5000, [](int32_t v) {
    EnvPatch p;
    p.altitude_m = v;
    return p;
  });
}

static void test_env_temp_offset_bounds_and_steps() {
  const float inf = std::numeric_limits<float>::infinity();
  for (float ok : {-10.0f, -9.9f, -0.1f, 0.0f, -0.0f, 0.1f, 0.3f, 5.5f, 9.9f,
                   10.0f}) {
    EnvPatch p;
    p.temp_offset_c = ok;
    expect_ok(errs_of<EnvCodec>(p), "temp_offset ok");
  }
  for (float bad : {-10.1f, -10.01f, 10.01f, 10.1f, -100.0f, 1e9f, -1e9f,
                    e4m::kNaN, inf, -inf}) {
    EnvPatch p;
    p.temp_offset_c = bad;
    expect_one(errs_of<EnvCodec>(p), "temp_offset_c", ErrorCode::Range,
               "temp_offset range");
  }
  for (float off_grid : {0.05f, 0.15f, 0.25f, -0.05f, 9.95f, 1.234f}) {
    EnvPatch p;
    p.temp_offset_c = off_grid;
    expect_one(errs_of<EnvCodec>(p), "temp_offset_c", ErrorCode::Format,
               "temp_offset step");
  }
}

static void test_env_every_tenth_survives_save_and_reload() {
  for (int tenths = -100; tenths <= 100; ++tenths) {
    Rig r;
    GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
    g.load();
    EnvPatch p;
    p.temp_offset_c = static_cast<float>(tenths) / 10.0f;
    p.altitude_m = tenths * 5 + 1;  // never both default
    TEST_ASSERT_TRUE(g.update(p).ok());
    GroupStore<EnvCodec> again(r.store, &r.sink, kCtx);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(LoadStatus::Ok),
                          static_cast<int>(again.load()));
    TEST_ASSERT_TRUE(again.get() == g.get());
    TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(tenths) / 10.0f,
                            again.get().temp_offset_c);
  }
}

// ----------------------------------------------------------------- net -----

// ---------------------------------------------------------------- mqtt -----

// ---------------------------------------------------------------- auth -----

void run_groups_tests() {
  RUN_TEST(test_unit_defaults);
  RUN_TEST(test_unit_numeric_bounds);
  RUN_TEST(test_unit_step_accepts_only_one_and_half);
  RUN_TEST(test_unit_cross_min_max);
  RUN_TEST(test_unit_out_of_range_reports_range_not_cross);
  RUN_TEST(test_unit_apply_is_partial_and_keeps_the_rest);
  RUN_TEST(test_limits_from_unit);
  RUN_TEST(test_env_defaults);
  RUN_TEST(test_env_altitude_bounds);
  RUN_TEST(test_env_temp_offset_bounds_and_steps);
  RUN_TEST(test_env_every_tenth_survives_save_and_reload);
  RUN_TEST(test_env_demand_defaults_match_the_sensors_core);
  RUN_TEST(test_env_demand_thresholds_map_field_by_field);
  RUN_TEST(test_env_demand_bounds);
  RUN_TEST(test_env_demand_cross_rules);
  RUN_TEST(test_env_cross_rules_use_the_current_values);
  RUN_TEST(test_env_reports_every_broken_rule_and_stores_nothing);
  RUN_TEST(test_env_stored_layout_version_4);
  RUN_TEST(test_env_version_3_blobs_load_with_the_default_interval);
  RUN_TEST(test_env_interval_bounds);
  RUN_TEST(test_env_version_2_blobs_load_with_the_outdoor_defaults);
  RUN_TEST(test_env_outdoor_bounds);
  RUN_TEST(test_env_source_values);
  RUN_TEST(test_env_a_source_needs_what_it_reads_from);
  RUN_TEST(test_env_outdoor_text_bounds);
  RUN_TEST(test_env_outdoor_round_trip);
  RUN_TEST(test_env_a_refused_outdoor_patch_stores_nothing);
  RUN_TEST(test_env_malformed_version_3_blobs_fall_back);
  RUN_TEST(test_env_version_1_blobs_still_load);
  RUN_TEST(test_env_malformed_or_inconsistent_blobs_fall_back);
}
