#include <unity.h>

#include <cmath>
#include <limits>

#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/product_events.hpp"
#include "suites.hpp"

using namespace e4m;
using namespace e4m::cn105;

namespace {

template <typename E>
struct Want {
  E value;
  uint8_t wire;
};

// Expected tables are spelled out here, independent of maps.hpp.
template <typename E, size_t N>
void check_map(const Want<E> (&want)[N]) {
  TEST_ASSERT_EQUAL_UINT(N, MapOf<E>::table.size());
  for (size_t i = 0; i < N; ++i) {
    TEST_ASSERT_TRUE(MapOf<E>::table[i].value == want[i].value);
    TEST_ASSERT_EQUAL_HEX8(want[i].wire, MapOf<E>::table[i].wire);
    // Both directions for every entry.
    auto enc = to_wire<E>(want[i].value);
    TEST_ASSERT_TRUE(enc.has_value());
    TEST_ASSERT_EQUAL_HEX8(want[i].wire, *enc);
    auto dec = from_wire<E>(want[i].wire);
    TEST_ASSERT_TRUE(dec.has_value());
    TEST_ASSERT_TRUE(*dec == want[i].value);
  }
  // Every other byte is unmapped: never coerced to the first entry.
  size_t mapped = 0;
  for (unsigned b = 0; b < 256; ++b) {
    if (from_wire<E>(static_cast<uint8_t>(b)).has_value()) ++mapped;
  }
  TEST_ASSERT_EQUAL_UINT(N, mapped);
}

}  // namespace

void test_power_map() {
  check_map<Power>({{Power::Off, 0x00}, {Power::On, 0x01}});
}

void test_mode_map() {
  check_map<Mode>({{Mode::Heat, 0x01},
                   {Mode::Dry, 0x02},
                   {Mode::Cool, 0x03},
                   {Mode::Fan, 0x07},
                   {Mode::Auto, 0x08}});
}

void test_fan_map() {
  check_map<Fan>({{Fan::Auto, 0x00},
                  {Fan::Quiet, 0x01},
                  {Fan::L1, 0x02},
                  {Fan::L2, 0x03},
                  {Fan::L3, 0x05},
                  {Fan::L4, 0x06}});
  TEST_ASSERT_FALSE(from_wire<Fan>(0x04).has_value());
}

void test_vane_map() {
  check_map<Vane>({{Vane::Auto, 0x00},
                   {Vane::P1, 0x01},
                   {Vane::P2, 0x02},
                   {Vane::P3, 0x03},
                   {Vane::P4, 0x04},
                   {Vane::P5, 0x05},
                   {Vane::Swing, 0x07}});
  TEST_ASSERT_FALSE(from_wire<Vane>(0x06).has_value());
}

void test_wide_vane_map() {
  check_map<WideVane>({{WideVane::LL, 0x01},
                       {WideVane::L, 0x02},
                       {WideVane::C, 0x03},
                       {WideVane::R, 0x04},
                       {WideVane::RR, 0x05},
                       {WideVane::Split, 0x08},
                       {WideVane::Swing, 0x0C}});
}

void test_timer_mode_map() {
  check_map<TimerMode>({{TimerMode::None, 0x00},
                        {TimerMode::Off, 0x01},
                        {TimerMode::On, 0x02},
                        {TimerMode::Both, 0x03}});
}

// An enum value outside its table (bad cast) has no wire byte.
void test_to_wire_rejects_out_of_range_enums() {
  TEST_ASSERT_FALSE(to_wire(static_cast<Power>(2)).has_value());
  TEST_ASSERT_FALSE(to_wire(static_cast<Mode>(5)).has_value());
  TEST_ASSERT_FALSE(to_wire(static_cast<Fan>(6)).has_value());
  TEST_ASSERT_FALSE(to_wire(static_cast<Vane>(7)).has_value());
  TEST_ASSERT_FALSE(to_wire(static_cast<WideVane>(7)).has_value());
  TEST_ASSERT_FALSE(to_wire(static_cast<Power>(255)).has_value());
}

void test_legacy_setpoint_map() {
  TEST_ASSERT_EQUAL_UINT(16, kLegacySetpointMap.size());
  for (int c = 16; c <= 31; ++c) {
    const uint8_t wire = static_cast<uint8_t>(31 - c);
    auto enc = legacy_setpoint_to_wire(c);
    TEST_ASSERT_TRUE(enc.has_value());
    TEST_ASSERT_EQUAL_HEX8(wire, *enc);
    auto dec = legacy_setpoint_from_wire(wire);
    TEST_ASSERT_TRUE(dec.has_value());
    TEST_ASSERT_EQUAL_UINT8(c, *dec);
    TEST_ASSERT_EQUAL_UINT8(c, kLegacySetpointMap[wire].value);
    TEST_ASSERT_EQUAL_HEX8(wire, kLegacySetpointMap[wire].wire);
  }
  // Doc table: 31 C = 00 ... 16 C = 0F.
  TEST_ASSERT_EQUAL_HEX8(0x00, *legacy_setpoint_to_wire(31));
  TEST_ASSERT_EQUAL_HEX8(0x09, *legacy_setpoint_to_wire(22));
  TEST_ASSERT_EQUAL_HEX8(0x0F, *legacy_setpoint_to_wire(16));
  TEST_ASSERT_FALSE(legacy_setpoint_to_wire(15).has_value());
  TEST_ASSERT_FALSE(legacy_setpoint_to_wire(32).has_value());
  TEST_ASSERT_FALSE(legacy_setpoint_to_wire(-1).has_value());
  for (unsigned b = 16; b < 256; ++b) {
    TEST_ASSERT_FALSE(
        legacy_setpoint_from_wire(static_cast<uint8_t>(b)).has_value());
  }
}

void test_extended_setpoint_round_trip() {
  for (int half = 20; half <= 62; ++half) {  // 10.0 .. 31.0
    const float c = static_cast<float>(half) / 2.0f;
    const uint8_t wire = static_cast<uint8_t>(half + 128);
    auto enc = extended_to_wire(c);
    TEST_ASSERT_TRUE(enc.has_value());
    TEST_ASSERT_EQUAL_HEX8(wire, *enc);
    auto dec = extended_setpoint_from_wire(wire);
    TEST_ASSERT_TRUE(dec.has_value());
    TEST_ASSERT_EQUAL_FLOAT(c, *dec);
  }
  TEST_ASSERT_EQUAL_HEX8(0xAD, *extended_to_wire(22.5f));
}

void test_extended_setpoint_unmapped() {
  for (unsigned b = 0; b < 256; ++b) {
    const bool want = b >= 148 && b <= 190;  // 10.0 .. 31.0 C
    TEST_ASSERT_EQUAL(want, extended_setpoint_from_wire(
                                static_cast<uint8_t>(b)).has_value());
  }
  TEST_ASSERT_FALSE(extended_to_wire(22.3f).has_value());  // off the grid
  TEST_ASSERT_FALSE(extended_to_wire(9.5f).has_value());
  TEST_ASSERT_FALSE(extended_to_wire(31.5f).has_value());
  TEST_ASSERT_FALSE(extended_to_wire(kNaN).has_value());
}

struct QCase {
  float in;
  float want;
};

// Legacy: whole degrees, round half up, never truncation, clamped 16..31.
void test_quantize_legacy_table() {
  for (int c = 16; c <= 31; ++c) {
    auto q = quantize_setpoint(static_cast<float>(c), false);
    TEST_ASSERT_TRUE(q.has_value());
    TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(c), *q);
    // Half a degree above rounds up (except at the top, clamped).
    auto h = quantize_setpoint(static_cast<float>(c) + 0.5f, false);
    TEST_ASSERT_TRUE(h.has_value());
    TEST_ASSERT_EQUAL_FLOAT(c == 31 ? 31.0f : static_cast<float>(c + 1), *h);
  }
  const QCase cases[] = {
      {22.9f, 23.0f},  {22.5f, 23.0f},   {22.49f, 22.0f}, {22.1f, 22.0f},
      {17.78f, 18.0f}, {15.5f, 16.0f},   {15.9f, 16.0f},  {15.4f, 16.0f},
      {16.0f, 16.0f},  {30.5f, 31.0f},   {31.0f, 31.0f},  {31.4f, 31.0f},
      {31.5f, 31.0f},  {45.0f, 31.0f},   {-3.0f, 16.0f},  {0.0f, 16.0f},
      {0.49999997f, 16.0f},
  };
  for (const QCase& k : cases) {
    auto q = quantize_setpoint(k.in, false);
    TEST_ASSERT_TRUE(q.has_value());
    TEST_ASSERT_EQUAL_FLOAT(k.want, *q);
  }
}

void test_quantize_extended_table() {
  for (int half = 20; half <= 62; ++half) {
    const float c = static_cast<float>(half) / 2.0f;
    auto q = quantize_setpoint(c, true);
    TEST_ASSERT_TRUE(q.has_value());
    TEST_ASSERT_EQUAL_FLOAT(c, *q);
  }
  const QCase cases[] = {
      {22.25f, 22.5f}, {22.24f, 22.0f}, {22.75f, 23.0f}, {22.74f, 22.5f},
      {22.9f, 23.0f},  {22.1f, 22.0f},  {9.9f, 10.0f},   {9.0f, 10.0f},
      {31.2f, 31.0f},  {31.6f, 31.0f},  {100.0f, 31.0f}, {-5.0f, 10.0f},
  };
  for (const QCase& k : cases) {
    auto q = quantize_setpoint(k.in, true);
    TEST_ASSERT_TRUE(q.has_value());
    TEST_ASSERT_EQUAL_FLOAT(k.want, *q);
  }
}

void test_quantize_hostile_floats() {
  const float inf = std::numeric_limits<float>::infinity();
  TEST_ASSERT_FALSE(quantize_setpoint(kNaN, false).has_value());
  TEST_ASSERT_FALSE(quantize_setpoint(kNaN, true).has_value());
  TEST_ASSERT_EQUAL_FLOAT(31.0f, *quantize_setpoint(inf, false));
  TEST_ASSERT_EQUAL_FLOAT(16.0f, *quantize_setpoint(-inf, false));
  TEST_ASSERT_EQUAL_FLOAT(31.0f, *quantize_setpoint(inf, true));
  TEST_ASSERT_EQUAL_FLOAT(10.0f, *quantize_setpoint(-inf, true));
  TEST_ASSERT_EQUAL_FLOAT(31.0f, *quantize_setpoint(3.4e38f, false));
  TEST_ASSERT_EQUAL_FLOAT(16.0f, *quantize_setpoint(-3.4e38f, false));
}

// The quantised value is always encodable in the matching encoding.
void test_quantize_result_is_encodable() {
  for (int i = -400; i <= 800; ++i) {
    const float in = static_cast<float>(i) / 16.0f;
    auto l = quantize_setpoint(in, false);
    TEST_ASSERT_TRUE(l.has_value());
    TEST_ASSERT_TRUE(legacy_setpoint_to_wire(static_cast<int>(*l)));
    TEST_ASSERT_EQUAL_FLOAT(std::floor(*l), *l);
    auto e = quantize_setpoint(in, true);
    TEST_ASSERT_TRUE(e.has_value());
    TEST_ASSERT_TRUE(extended_to_wire(*e).has_value());
  }
}

void test_quantize_remote_temp() {
  const QCase cases[] = {
      {22.5f, 22.5f}, {22.25f, 22.5f}, {22.24f, 22.0f}, {22.4f, 22.5f},
      {10.0f, 10.0f}, {9.99f, 10.0f},  {0.0f, 10.0f},   {-40.0f, 10.0f},
      {41.0f, 41.0f}, {41.2f, 41.0f},  {41.3f, 41.0f},  {63.5f, 41.0f},
      {1000.0f, 41.0f},
  };
  for (const QCase& k : cases) {
    auto q = quantize_remote_temp(k.in);
    TEST_ASSERT_TRUE(q.has_value());
    TEST_ASSERT_EQUAL_FLOAT(k.want, *q);
  }
  TEST_ASSERT_FALSE(quantize_remote_temp(kNaN).has_value());
  const float inf = std::numeric_limits<float>::infinity();
  TEST_ASSERT_EQUAL_FLOAT(41.0f, *quantize_remote_temp(inf));
  TEST_ASSERT_EQUAL_FLOAT(10.0f, *quantize_remote_temp(-inf));
}

void run_map_tests() {
  RUN_TEST(test_power_map);
  RUN_TEST(test_mode_map);
  RUN_TEST(test_fan_map);
  RUN_TEST(test_vane_map);
  RUN_TEST(test_wide_vane_map);
  RUN_TEST(test_timer_mode_map);
  RUN_TEST(test_to_wire_rejects_out_of_range_enums);
  RUN_TEST(test_legacy_setpoint_map);
  RUN_TEST(test_extended_setpoint_round_trip);
  RUN_TEST(test_extended_setpoint_unmapped);
  RUN_TEST(test_quantize_legacy_table);
  RUN_TEST(test_quantize_extended_table);
  RUN_TEST(test_quantize_hostile_floats);
  RUN_TEST(test_quantize_result_is_encodable);
  RUN_TEST(test_quantize_remote_temp);
}
