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
#include "e4m/types.hpp"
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

bool contains_bytes(const void* obj, size_t n, std::string_view needle) {
  const char* p = static_cast<const char*>(obj);
  for (size_t i = 0; i + needle.size() <= n; ++i) {
    if (std::memcmp(p + i, needle.data(), needle.size()) == 0) return true;
  }
  return false;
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
  const e4m::sensors::DemandThresholds t = e4m::sensors::demand_from(s);
  TEST_ASSERT_EQUAL_UINT16(201, t.vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(202, t.vent_iaq_off);
  TEST_ASSERT_EQUAL_UINT8(71, t.vent_rh_on);
  TEST_ASSERT_EQUAL_UINT8(72, t.vent_rh_off);
  TEST_ASSERT_EQUAL_UINT8(21, t.humid_rh_on);
  TEST_ASSERT_EQUAL_UINT8(22, t.humid_rh_off);
  TEST_ASSERT_EQUAL_UINT16(1234, t.dwell_s);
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

// Version 2 layout: i16 tenths, i16 alt, u16 u16, 4 x u8, u16; little endian.
static void test_env_stored_layout_version_2() {
  Rig r;
  GroupStore<EnvCodec> g(r.store, &r.sink, kCtx);
  g.load();
  TEST_ASSERT_TRUE(g.update(full_demand_patch()).changed);
  const uint8_t body[] = {2,    0xF1, 0xFF, 0xA4, 0x01, 0x90, 0x01, 0x5E,
                          0x01, 90,   85,   15,   20,   0x10, 0x0E};
  const std::vector<uint8_t> raw = r.store.raw("env");
  TEST_ASSERT_EQUAL_UINT(sizeof body + 4, raw.size());
  TEST_ASSERT_EQUAL_UINT8_ARRAY(body, raw.data(), sizeof body);

  GroupStore<EnvCodec> again(r.store, &r.sink, kCtx);
  TEST_ASSERT_TRUE(again.load() == LoadStatus::Ok);
  TEST_ASSERT_TRUE(again.get() == g.get());
  TEST_ASSERT_EQUAL_UINT16(400, again.get().vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(350, again.get().vent_iaq_off);
  TEST_ASSERT_EQUAL_UINT8(90, again.get().vent_rh_on);
  TEST_ASSERT_EQUAL_UINT8(85, again.get().vent_rh_off);
  TEST_ASSERT_EQUAL_UINT8(15, again.get().humid_rh_on);
  TEST_ASSERT_EQUAL_UINT8(20, again.get().humid_rh_off);
  TEST_ASSERT_EQUAL_UINT16(3600, again.get().demand_dwell_s);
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

    // The next change rewrites it as version 2 without losing anything.
    EnvPatch p;
    p.demand_dwell_s = 60;
    TEST_ASSERT_TRUE(g.update(p).changed);
    TEST_ASSERT_EQUAL_UINT8(2, r.store.raw("env")[0]);
    GroupStore<EnvCodec> again(r.store, &r.sink, kCtx);
    TEST_ASSERT_TRUE(again.load() == LoadStatus::Ok);
    want.demand_dwell_s = 60;
    TEST_ASSERT_TRUE(again.get() == want);
  }
}

static std::vector<uint8_t> env_blob(std::vector<uint8_t> body) {
  const size_t n = body.size();
  body.resize(n + 4);
  seal_blob(body.data(), n, body.size());
  return body;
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

static void test_net_defaults_use_the_mac() {
  const NetSettings d = NetCodec::defaults(kCtx);
  TEST_ASSERT_EQUAL_STRING("hvac-0af1b2", d.hostname.c_str());
  TEST_ASSERT_TRUE(d.ssid.empty());
  TEST_ASSERT_TRUE(d.psk.empty());
  TEST_ASSERT_EQUAL_STRING("pool.ntp.org", d.ntp_server.c_str());
}

static void test_net_string_bounds() {
  struct Field {
    const char* name;
    size_t lo, hi;
    ErrorCode empty_code;  // what an empty value yields (if lo > 0)
    NetPatch (*mk)(std::string_view);
  };
  const Field fields[] = {
      {"hostname", 1, 32, ErrorCode::Required,
       [](std::string_view s) { NetPatch p; p.hostname = s; return p; }},
      {"ssid", 0, 32, ErrorCode::Required,
       [](std::string_view s) { NetPatch p; p.ssid = s; return p; }},
      {"psk", 8, 63, ErrorCode::Length,
       [](std::string_view s) { NetPatch p; p.psk = s; return p; }},
      {"ntp_server", 0, 64, ErrorCode::Required,
       [](std::string_view s) { NetPatch p; p.ntp_server = s; return p; }},
  };
  for (const Field& f : fields) {
    const std::string at_lo = rep(f.lo), at_hi = rep(f.hi),
                      over = rep(f.hi + 1);
    expect_ok(errs_of<NetCodec>(f.mk(at_lo)), f.name);
    expect_ok(errs_of<NetCodec>(f.mk(at_hi)), f.name);
    expect_one(errs_of<NetCodec>(f.mk(over)), f.name, ErrorCode::Length,
               f.name);
    if (f.lo > 0) {
      const std::string under = rep(f.lo - 1);
      // psk 7 chars is Length; hostname/empty is Required.
      expect_one(errs_of<NetCodec>(f.mk(under)), f.name, f.empty_code, f.name);
    }
  }
  // Psk is the one with a gap: empty (open network) is valid, 1..7 is not.
  NetPatch open_net;
  open_net.psk = "";
  expect_ok(errs_of<NetCodec>(open_net), "open network");
}

static void test_net_format_errors() {
  NetPatch p;
  p.hostname = "Bad_Name";
  expect_one(errs_of<NetCodec>(p), "hostname", ErrorCode::Format, "hostname");
  NetPatch q;
  q.ssid = std::string_view("ab\0c", 4);
  expect_one(errs_of<NetCodec>(q), "ssid", ErrorCode::Format, "ssid nul");
  NetPatch r;
  r.ntp_server = "ntp server";
  expect_one(errs_of<NetCodec>(r), "ntp_server", ErrorCode::Format, "ntp");
}

static void test_net_secret_is_write_only_with_keep_set_clear() {
  Rig r;
  GroupStore<NetCodec> g(r.store, &r.sink, kCtx);
  g.load();
  TEST_ASSERT_FALSE(public_view(g.get()).psk_set);

  NetPatch set;
  set.psk = "correct horse";
  TEST_ASSERT_TRUE(g.update(set).ok());
  TEST_ASSERT_TRUE(public_view(g.get()).psk_set);
  TEST_ASSERT_EQUAL_STRING("correct horse", g.get().psk.c_str());

  NetPatch keep;  // psk absent
  keep.ssid = "home";
  TEST_ASSERT_TRUE(g.update(keep).ok());
  TEST_ASSERT_EQUAL_STRING("correct horse", g.get().psk.c_str());
  TEST_ASSERT_TRUE(public_view(g.get()).psk_set);

  NetPatch clear;
  clear.clear_psk = true;
  TEST_ASSERT_TRUE(g.update(clear).ok());
  TEST_ASSERT_TRUE(g.get().psk.empty());
  TEST_ASSERT_FALSE(public_view(g.get()).psk_set);

  NetPatch set_again;
  set_again.psk = "another secret";
  TEST_ASSERT_TRUE(g.update(set_again).ok());
  NetPatch empty_value;  // present but empty also deletes
  empty_value.psk = "";
  TEST_ASSERT_TRUE(g.update(empty_value).ok());
  TEST_ASSERT_FALSE(public_view(g.get()).psk_set);
}

static void test_net_set_and_clear_together_is_a_conflict() {
  NetPatch p;
  p.psk = "some passphrase";
  p.clear_psk = true;
  expect_one(errs_of<NetCodec>(p), "psk", ErrorCode::Cross, "psk+clear");
  NetPatch ok;  // clearing while sending an empty value is consistent
  ok.psk = "";
  ok.clear_psk = true;
  expect_ok(errs_of<NetCodec>(ok), "empty+clear");
}

static void test_net_public_view_never_holds_the_secret() {
  NetSettings s = NetCodec::defaults(kCtx);
  s.psk.set("sup3r-s3cret-psk");
  const NetPublic v = public_view(s);
  TEST_ASSERT_TRUE(v.psk_set);
  TEST_ASSERT_FALSE(contains_bytes(&v, sizeof v, "sup3r-s3cret-psk"));
  TEST_ASSERT_FALSE(contains_bytes(&v, sizeof v, "s3cret"));
  TEST_ASSERT_EQUAL_STRING(s.hostname.c_str(), v.hostname.c_str());
}

static void test_net_atomic_rejection_with_several_errors() {
  Rig r;
  GroupStore<NetCodec> g(r.store, &r.sink, kCtx);
  g.load();
  NetPatch good;
  good.ssid = "keepme";
  TEST_ASSERT_TRUE(g.update(good).ok());
  const NetSettings before = g.get();
  const auto stored = r.store.raw("net");

  const std::string long_ssid = rep(33);
  NetPatch bad;
  bad.hostname = "UPPER";
  bad.ssid = long_ssid;
  bad.psk = "short";
  bad.ntp_server = "bad host";
  const Result res = g.update(bad);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Status::Invalid),
                        static_cast<int>(res.status));
  TEST_ASSERT_EQUAL_UINT(4, res.errors.size());
  TEST_ASSERT_TRUE(res.errors.has("hostname", ErrorCode::Format));
  TEST_ASSERT_TRUE(res.errors.has("ssid", ErrorCode::Length));
  TEST_ASSERT_TRUE(res.errors.has("psk", ErrorCode::Length));
  TEST_ASSERT_TRUE(res.errors.has("ntp_server", ErrorCode::Format));
  TEST_ASSERT_TRUE(g.get() == before);
  TEST_ASSERT_TRUE(r.store.raw("net") == stored);
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count());
}

static void test_net_round_trip_with_all_fields() {
  Rig r;
  GroupStore<NetCodec> g(r.store, &r.sink, kCtx);
  g.load();
  const std::string psk = rep(63, 'p');
  NetPatch p;
  p.hostname = "kitchen-ac";
  p.ssid = "My Wi-Fi \xC3\xA9";
  p.psk = psk;
  p.ntp_server = "ntp.example.org";
  TEST_ASSERT_TRUE(g.update(p).ok());
  GroupStore<NetCodec> again(r.store, &r.sink, kCtx);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(LoadStatus::Ok),
                        static_cast<int>(again.load()));
  TEST_ASSERT_TRUE(again.get() == g.get());
  TEST_ASSERT_EQUAL_STRING("kitchen-ac", again.get().hostname.c_str());
}

// ---------------------------------------------------------------- mqtt -----

static void test_mqtt_defaults() {
  const MqttSettings d = MqttCodec::defaults(kCtx);
  TEST_ASSERT_TRUE(d.host.empty());
  TEST_ASSERT_EQUAL_UINT16(1883, d.port);
  TEST_ASSERT_TRUE(d.user.empty());
  TEST_ASSERT_TRUE(d.password.empty());
  TEST_ASSERT_EQUAL_STRING("e4m/{host}", d.base_topic.c_str());
  TEST_ASSERT_TRUE(d.discovery);
  TEST_ASSERT_EQUAL_STRING("homeassistant", d.discovery_prefix.c_str());
  TEST_ASSERT_EQUAL_UINT16(30, d.env_interval_s);
}

static void test_mqtt_numeric_bounds() {
  int_bounds<MqttCodec>("port", 1, 65535, [](int32_t v) {
    MqttPatch p;
    p.port = v;
    return p;
  });
  // Spec "Additions": 10..300 (not 15).
  int_bounds<MqttCodec>("env_interval_s", 10, 300, [](int32_t v) {
    MqttPatch p;
    p.env_interval_s = v;
    return p;
  });
}

static void test_mqtt_string_bounds() {
  struct Field {
    const char* name;
    size_t lo, hi;
    ErrorCode under;
    MqttPatch (*mk)(std::string_view);
  };
  const Field fields[] = {
      {"host", 0, 64, ErrorCode::Required,
       [](std::string_view s) { MqttPatch p; p.host = s; return p; }},
      {"user", 0, 64, ErrorCode::Required,
       [](std::string_view s) { MqttPatch p; p.user = s; return p; }},
      {"password", 0, 64, ErrorCode::Required,
       [](std::string_view s) { MqttPatch p; p.password = s; return p; }},
      {"base_topic", 1, 64, ErrorCode::Required,
       [](std::string_view s) { MqttPatch p; p.base_topic = s; return p; }},
      {"discovery_prefix", 1, 32, ErrorCode::Required,
       [](std::string_view s) {
         MqttPatch p;
         p.discovery_prefix = s;
         return p;
       }},
  };
  for (const Field& f : fields) {
    const std::string at_lo = rep(f.lo), at_hi = rep(f.hi),
                      over = rep(f.hi + 1);
    expect_ok(errs_of<MqttCodec>(f.mk(at_lo)), f.name);
    expect_ok(errs_of<MqttCodec>(f.mk(at_hi)), f.name);
    expect_one(errs_of<MqttCodec>(f.mk(over)), f.name, ErrorCode::Length,
               f.name);
    if (f.lo > 0) {
      expect_one(errs_of<MqttCodec>(f.mk(std::string_view())), f.name,
                 f.under, f.name);
    }
  }
}

static void test_mqtt_format_errors() {
  struct Case {
    const char* field;
    MqttPatch p;
  };
  MqttPatch host, user, pass, topic, prefix;
  host.host = "bro ker";
  user.user = "a\nb";
  pass.password = std::string_view("p\0w", 3);
  topic.base_topic = "e4m/#";
  prefix.discovery_prefix = "ha/+";
  expect_one(errs_of<MqttCodec>(host), "host", ErrorCode::Format, "host");
  expect_one(errs_of<MqttCodec>(user), "user", ErrorCode::Format, "user");
  expect_one(errs_of<MqttCodec>(pass), "password", ErrorCode::Format, "pass");
  expect_one(errs_of<MqttCodec>(topic), "base_topic", ErrorCode::Format,
             "topic");
  expect_one(errs_of<MqttCodec>(prefix), "discovery_prefix", ErrorCode::Format,
             "prefix");
}

static void test_mqtt_password_secret_semantics() {
  Rig r;
  GroupStore<MqttCodec> g(r.store, &r.sink, kCtx);
  g.load();
  TEST_ASSERT_FALSE(public_view(g.get()).password_set);

  MqttPatch set;
  set.password = "broker-pass";
  set.host = "broker.local";
  TEST_ASSERT_TRUE(g.update(set).ok());
  TEST_ASSERT_TRUE(public_view(g.get()).password_set);

  MqttPatch keep;
  keep.port = 8883;
  TEST_ASSERT_TRUE(g.update(keep).ok());
  TEST_ASSERT_EQUAL_STRING("broker-pass", g.get().password.c_str());

  const MqttPublic v = public_view(g.get());
  TEST_ASSERT_FALSE(contains_bytes(&v, sizeof v, "broker-pass"));
  TEST_ASSERT_EQUAL_STRING("broker.local", v.host.c_str());

  MqttPatch conflict;
  conflict.password = "x";
  conflict.clear_password = true;
  expect_one(errs_of<MqttCodec>(g.get(), conflict), "password",
             ErrorCode::Cross, "conflict");

  MqttPatch clear;
  clear.clear_password = true;
  TEST_ASSERT_TRUE(g.update(clear).ok());
  TEST_ASSERT_TRUE(g.get().password.empty());
  TEST_ASSERT_FALSE(public_view(g.get()).password_set);
  TEST_ASSERT_EQUAL_STRING("broker.local", g.get().host.c_str());
}

static void test_mqtt_atomic_rejection_with_several_errors() {
  Rig r;
  GroupStore<MqttCodec> g(r.store, &r.sink, kCtx);
  g.load();
  const MqttSettings before = g.get();

  const std::string long_user = rep(65);
  MqttPatch bad;
  bad.host = "bad host";
  bad.port = 0;
  bad.user = long_user;
  bad.base_topic = "a//b";
  bad.discovery_prefix = "";
  bad.env_interval_s = 5;
  bad.discovery = false;  // valid, must not leak through
  const Result res = g.update(bad);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Status::Invalid),
                        static_cast<int>(res.status));
  TEST_ASSERT_EQUAL_UINT(6, res.errors.size());
  TEST_ASSERT_TRUE(res.errors.has("host", ErrorCode::Format));
  TEST_ASSERT_TRUE(res.errors.has("port", ErrorCode::Range));
  TEST_ASSERT_TRUE(res.errors.has("user", ErrorCode::Length));
  TEST_ASSERT_TRUE(res.errors.has("base_topic", ErrorCode::Format));
  TEST_ASSERT_TRUE(res.errors.has("discovery_prefix", ErrorCode::Required));
  TEST_ASSERT_TRUE(res.errors.has("env_interval_s", ErrorCode::Range));
  TEST_ASSERT_TRUE(g.get() == before);
  TEST_ASSERT_TRUE(g.get().discovery);
  TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());
  TEST_ASSERT_EQUAL_UINT(0, r.sink.count());
}

static void test_mqtt_round_trip_with_all_fields() {
  Rig r;
  GroupStore<MqttCodec> g(r.store, &r.sink, kCtx);
  g.load();
  const std::string pw = rep(64, 'x');
  MqttPatch p;
  p.host = "192.168.1.10";
  p.port = 8883;
  p.user = "user";
  p.password = pw;
  p.base_topic = "home/{host}/ac";
  p.discovery = false;
  p.discovery_prefix = "ha";
  p.env_interval_s = 60;
  TEST_ASSERT_TRUE(g.update(p).ok());
  GroupStore<MqttCodec> again(r.store, &r.sink, kCtx);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(LoadStatus::Ok),
                        static_cast<int>(again.load()));
  TEST_ASSERT_TRUE(again.get() == g.get());
  TEST_ASSERT_FALSE(again.get().discovery);
  TEST_ASSERT_EQUAL_UINT16(8883, again.get().port);
}

// ---------------------------------------------------------------- auth -----

static void test_auth_is_an_opaque_versioned_record() {
  Rig r;
  GroupStore<AuthCodec> g(r.store, &r.sink, kCtx);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(LoadStatus::Missing),
                        static_cast<int>(g.load()));
  TEST_ASSERT_FALSE(public_view(g.get()).set);

  uint8_t rec[kAuthMax];
  for (size_t i = 0; i < sizeof rec; ++i) rec[i] = static_cast<uint8_t>(i * 3);
  AuthPatch p{rec, 52};
  TEST_ASSERT_TRUE(g.update(p).ok());
  TEST_ASSERT_TRUE(public_view(g.get()).set);
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(e4m::ConfigGroup::Auth),
                        static_cast<int>(r.sink.calls[0]));

  GroupStore<AuthCodec> again(r.store, &r.sink, kCtx);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(LoadStatus::Ok),
                        static_cast<int>(again.load()));
  TEST_ASSERT_EQUAL_UINT(52, again.get().len);
  TEST_ASSERT_EQUAL_MEMORY(rec, again.get().data.data(), 52);
}

static void test_auth_record_size_bounds() {
  uint8_t rec[kAuthMax + 1] = {};
  expect_one(errs_of<AuthCodec>(AuthPatch{rec, 0}), "auth", ErrorCode::Required,
             "len 0");
  expect_one(errs_of<AuthCodec>(AuthPatch{nullptr, 8}), "auth",
             ErrorCode::Required, "null");
  expect_ok(errs_of<AuthCodec>(AuthPatch{rec, 1}), "len 1");
  expect_ok(errs_of<AuthCodec>(AuthPatch{rec, kAuthMax}), "len max");
  expect_one(errs_of<AuthCodec>(AuthPatch{rec, kAuthMax + 1}), "auth",
             ErrorCode::Length, "len max+1");
}

static void test_auth_public_view_has_no_bytes() {
  AuthRecord rec;
  rec.len = 4;
  std::memcpy(rec.data.data(), "KEY!", 4);
  const AuthPublic v = public_view(rec);
  TEST_ASSERT_TRUE(v.set);
  TEST_ASSERT_FALSE(contains_bytes(&v, sizeof v, "KEY!"));
}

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
  RUN_TEST(test_env_stored_layout_version_2);
  RUN_TEST(test_env_version_1_blobs_still_load);
  RUN_TEST(test_env_malformed_or_inconsistent_blobs_fall_back);
  RUN_TEST(test_net_defaults_use_the_mac);
  RUN_TEST(test_net_string_bounds);
  RUN_TEST(test_net_format_errors);
  RUN_TEST(test_net_secret_is_write_only_with_keep_set_clear);
  RUN_TEST(test_net_set_and_clear_together_is_a_conflict);
  RUN_TEST(test_net_public_view_never_holds_the_secret);
  RUN_TEST(test_net_atomic_rejection_with_several_errors);
  RUN_TEST(test_net_round_trip_with_all_fields);
  RUN_TEST(test_mqtt_defaults);
  RUN_TEST(test_mqtt_numeric_bounds);
  RUN_TEST(test_mqtt_string_bounds);
  RUN_TEST(test_mqtt_format_errors);
  RUN_TEST(test_mqtt_password_secret_semantics);
  RUN_TEST(test_mqtt_atomic_rejection_with_several_errors);
  RUN_TEST(test_mqtt_round_trip_with_all_fields);
  RUN_TEST(test_auth_is_an_opaque_versioned_record);
  RUN_TEST(test_auth_record_size_bounds);
  RUN_TEST(test_auth_public_view_has_no_bytes);
}
