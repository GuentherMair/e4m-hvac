#include <unity.h>

#include "e4m/product_api/snapshot.hpp"

namespace {

using namespace e4m;
using namespace e4m::api;

void test_snapshot_starts_empty() {
  ProductSnapshot s;
  Limits l;
  l.min_c = 18;
  s.set_limits(l, false);
  const ProductState g = s.get();
  TEST_ASSERT_EQUAL_UINT8(18, g.limits.min_c);
  TEST_ASSERT_FALSE(g.hvac.link);
  TEST_ASSERT_FALSE(g.hvac.have_settings);
  TEST_ASSERT_FALSE(g.hvac.stale);
  TEST_ASSERT_FALSE(g.env.present);
}

void test_snapshot_extended_latch_survives_a_limits_reload() {
  ProductSnapshot s;
  TEST_ASSERT_FALSE(s.get().limits.extended);
  TEST_ASSERT_TRUE(s.set_extended(true));   // changed
  TEST_ASSERT_FALSE(s.set_extended(true));  // same value, nothing to announce
  TEST_ASSERT_TRUE(s.get().limits.extended);
  Limits l;  // the settings-derived limits never carry the latch
  l.min_c = 20;
  l.max_c = 26;
  s.set_limits(l, false);
  const ProductState g = s.get();
  TEST_ASSERT_EQUAL_UINT8(20, g.limits.min_c);
  TEST_ASSERT_EQUAL_UINT8(26, g.limits.max_c);
  TEST_ASSERT_TRUE(g.limits.extended);
  TEST_ASSERT_TRUE(s.set_extended(false));
  TEST_ASSERT_FALSE(s.get().limits.extended);
}

void test_snapshot_display_unit_follows_the_settings() {
  ProductSnapshot s;
  TEST_ASSERT_FALSE(s.get().display_f);
  s.set_limits(Limits{}, true);
  TEST_ASSERT_TRUE(s.get().display_f);
  s.set_hvac_link(true);  // other writers keep it
  TEST_ASSERT_TRUE(s.get().display_f);
  s.set_limits(Limits{}, false);
  TEST_ASSERT_FALSE(s.get().display_f);
}

void test_snapshot_hvac_stale_rule() {
  ProductSnapshot s;
  s.set_hvac_link(false);
  TEST_ASSERT_FALSE(s.get().hvac.stale);  // nothing known yet
  HvacSettings hs;
  hs.power = Power::On;
  hs.setpoint_c = 21.5f;
  s.set_hvac_link(true);
  s.set_hvac_settings(hs);
  ProductState g = s.get();
  TEST_ASSERT_TRUE(g.hvac.link);
  TEST_ASSERT_TRUE(g.hvac.have_settings);
  TEST_ASSERT_FALSE(g.hvac.stale);
  TEST_ASSERT_EQUAL_FLOAT(21.5f, g.hvac.settings.setpoint_c);
  s.set_hvac_link(false);
  TEST_ASSERT_TRUE(s.get().hvac.stale);
  s.set_hvac_link(true);
  TEST_ASSERT_FALSE(s.get().hvac.stale);

  ProductSnapshot t;
  HvacStatus st;
  st.operating = true;
  t.set_hvac_status(st);  // known data while the link is still down
  TEST_ASSERT_TRUE(t.get().hvac.stale);
  TEST_ASSERT_TRUE(t.get().hvac.have_status);
}

void test_snapshot_env() {
  ProductSnapshot s;
  EnvReading r;
  r.t_c = 22.0f;
  s.set_env_reading(r);
  ProductState g = s.get();
  TEST_ASSERT_TRUE(g.env.present);
  TEST_ASSERT_TRUE(g.env.have_reading);
  TEST_ASSERT_EQUAL_FLOAT(22.0f, g.env.reading.t_c);
  s.set_sensor_present({true, SensorKind::Bme688});
  TEST_ASSERT_EQUAL_INT(static_cast<int>(SensorKind::Bme688),
                        static_cast<int>(s.get().env.kind));
  TEST_ASSERT_FALSE(s.get().env.has_iaq);
  s.set_env_iaq(true);
  s.set_sensor_present({false, SensorKind::Bme688});
  g = s.get();
  TEST_ASSERT_TRUE(g.env.has_iaq);  // a build fact, not a sensor fact
  TEST_ASSERT_FALSE(g.env.present);
  TEST_ASSERT_FALSE(g.env.have_reading);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(SensorKind::None),
                        static_cast<int>(g.env.kind));
}

}  // namespace

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_snapshot_starts_empty);
  RUN_TEST(test_snapshot_extended_latch_survives_a_limits_reload);
  RUN_TEST(test_snapshot_display_unit_follows_the_settings);
  RUN_TEST(test_snapshot_hvac_stale_rule);
  RUN_TEST(test_snapshot_env);
  return UNITY_END();
}
