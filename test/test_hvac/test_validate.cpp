#include <unity.h>

#include <cmath>

#include "e4m/cn105/maps.hpp"
#include "e4m/hvac/validate.hpp"
#include "e4m/units/convert.hpp"
#include "suites.hpp"

using namespace e4m;
using namespace e4m::hvac;

namespace {

SettingsPatch temp(float c) {
  SettingsPatch p;
  p.setpoint_c = c;
  return p;
}

SettingsPatch raw_mode(uint8_t v) {
  SettingsPatch p;
  p.mode = static_cast<Mode>(v);
  return p;
}

struct Case {
  const char* name;
  SettingsPatch patch;
  Limits limits;
  bool extended;
  std::optional<CmdReason> want;  // nullopt: accepted
};

Limits lim(uint8_t lo, uint8_t hi, float step = 1.0f, bool heat = true) {
  Limits l;
  l.min_c = lo;
  l.max_c = hi;
  l.step = step;
  l.heat_supported = heat;
  return l;
}

}  // namespace

void test_validate_table() {
  const float nan = kNaN;
  const float inf = __builtin_inff();
  SettingsPatch nan_vane;
  nan_vane.vane = static_cast<Vane>(9);
  SettingsPatch bad_power;
  bad_power.power = static_cast<Power>(2);
  SettingsPatch bad_fan;
  bad_fan.fan = static_cast<Fan>(6);
  SettingsPatch bad_wide;
  bad_wide.wide_vane = static_cast<WideVane>(7);
  SettingsPatch heat;
  heat.mode = Mode::Heat;
  SettingsPatch heat_and_temp = temp(30.0f);
  heat_and_temp.mode = Mode::Heat;
  SettingsPatch bad_and_range = temp(99.0f);
  bad_and_range.fan = static_cast<Fan>(77);

  const Case cases[] = {
      {"empty", SettingsPatch{}, lim(16, 31), false, CmdReason::Invalid},
      {"temp min-1", temp(15.0f), lim(16, 31), false, CmdReason::Range},
      {"temp min", temp(16.0f), lim(16, 31), false, std::nullopt},
      {"temp max", temp(31.0f), lim(16, 31), false, std::nullopt},
      {"temp max+1", temp(32.0f), lim(16, 31), false, CmdReason::Range},
      {"temp rounds into range", temp(15.6f), lim(16, 31), false,
       std::nullopt},
      {"temp rounds out of range", temp(31.5f), lim(16, 31), false,
       CmdReason::Range},
      {"user limits low", temp(17.0f), lim(18, 26), false, CmdReason::Range},
      {"user limits high", temp(27.0f), lim(18, 26), false, CmdReason::Range},
      {"user limits edge", temp(26.0f), lim(18, 26), false, std::nullopt},
      {"nan", temp(nan), lim(16, 31), false, CmdReason::Invalid},
      {"inf", temp(inf), lim(16, 31), false, CmdReason::Invalid},
      {"-inf", temp(-inf), lim(16, 31), false, CmdReason::Invalid},
      {"half step legacy", temp(22.5f), lim(16, 31, 0.5f), false,
       std::nullopt},
      {"half step extended", temp(22.5f), lim(16, 31, 0.5f), true,
       std::nullopt},
      {"hardware min extended", temp(10.0f), lim(10, 31, 0.5f), true,
       std::nullopt},
      {"hardware min legacy below", temp(12.0f), lim(10, 31), false,
       CmdReason::Range},
      {"hardware min extended below", temp(9.5f), lim(9, 31, 0.5f), true,
       CmdReason::Range},
      {"bad mode", raw_mode(9), lim(16, 31), false, CmdReason::Invalid},
      {"bad vane", nan_vane, lim(16, 31), false, CmdReason::Invalid},
      {"bad power", bad_power, lim(16, 31), false, CmdReason::Invalid},
      {"bad fan", bad_fan, lim(16, 31), false, CmdReason::Invalid},
      {"bad wide vane", bad_wide, lim(16, 31), false, CmdReason::Invalid},
      {"heat allowed", heat, lim(16, 31), false, std::nullopt},
      {"heat unsupported", heat, lim(16, 31, 1.0f, false), false,
       CmdReason::Unsupported},
      {"heat unsupported beats range", heat_and_temp,
       lim(16, 26, 1.0f, false), false, CmdReason::Unsupported},
      {"invalid beats range", bad_and_range, lim(16, 31), false,
       CmdReason::Invalid},
  };
  for (const Case& c : cases) {
    const VetResult v = vet_patch(c.patch, c.limits, c.extended);
    TEST_ASSERT_EQUAL_MESSAGE(c.want.has_value(), v.reject.has_value(),
                              c.name);
    if (c.want) {
      TEST_ASSERT_EQUAL_MESSAGE(static_cast<int>(*c.want),
                                static_cast<int>(*v.reject), c.name);
    }
  }
}

void test_validate_normalises_setpoint() {
  struct Row {
    float in;
    float step;
    bool ext;
    float want;
  };
  const Row rows[] = {
      {22.0f, 1.0f, false, 22.0f}, {22.4f, 1.0f, false, 22.0f},
      {22.5f, 1.0f, false, 23.0f}, {22.5f, 0.5f, false, 23.0f},
      {22.5f, 0.5f, true, 22.5f},  {22.7f, 0.5f, true, 22.5f},
      {22.8f, 0.5f, true, 23.0f},  {22.5f, 1.0f, true, 23.0f},
      {16.4f, 1.0f, false, 16.0f}, {31.4f, 1.0f, false, 31.0f},
  };
  for (const Row& r : rows) {
    const VetResult v = vet_patch(temp(r.in), lim(16, 31, r.step), r.ext);
    TEST_ASSERT_FALSE(v.reject.has_value());
    TEST_ASSERT_EQUAL_FLOAT(r.want, *v.patch.setpoint_c);
    // What the encoder sends is exactly what the command was normalised to.
    TEST_ASSERT_EQUAL_FLOAT(
        r.want, *cn105::quantize_setpoint(*v.patch.setpoint_c, r.ext));
  }
}

void test_validate_keeps_other_fields() {
  SettingsPatch p;
  p.power = Power::On;
  p.fan = Fan::L3;
  p.wide_vane = WideVane::Swing;
  const VetResult v = vet_patch(p, lim(16, 31), false);
  TEST_ASSERT_FALSE(v.reject.has_value());
  TEST_ASSERT_TRUE(v.patch.power && *v.patch.power == Power::On);
  TEST_ASSERT_TRUE(v.patch.fan && *v.patch.fan == Fan::L3);
  TEST_ASSERT_TRUE(v.patch.wide_vane && *v.patch.wide_vane == WideVane::Swing);
  TEST_ASSERT_FALSE(v.patch.mode.has_value());
  TEST_ASSERT_FALSE(v.patch.setpoint_c.has_value());
}

void run_validate_tests() {
  RUN_TEST(test_validate_table);
  RUN_TEST(test_validate_normalises_setpoint);
  RUN_TEST(test_validate_keeps_other_fields);
}
