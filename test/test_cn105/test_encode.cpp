#include <unity.h>

#include <cmath>
#include <limits>

#include "e4m/cn105/decoder.hpp"
#include "e4m/cn105/encode.hpp"
#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/product_events.hpp"
#include "helpers.hpp"
#include "suites.hpp"

using namespace e4m;
using namespace e4m::cn105;

namespace {

// Header, length and checksum are right and the decoder accepts it.
void expect_well_formed(const Packet22& p) {
  TEST_ASSERT_EQUAL_HEX8(0xFC, p[0]);
  TEST_ASSERT_EQUAL_HEX8(0x01, p[2]);
  TEST_ASSERT_EQUAL_HEX8(0x30, p[3]);
  TEST_ASSERT_EQUAL_HEX8(0x10, p[4]);
  TEST_ASSERT_EQUAL_HEX8(checksum(p.data(), 21), p[21]);
  Decoder d;
  auto frames = decode_all(d, p.data(), p.size());
  TEST_ASSERT_EQUAL_UINT(1, frames.size());
  TEST_ASSERT_EQUAL_UINT8(16, frames[0].len);
}

Packet22 set_of(const SettingsPatch& patch, SetContext ctx = {}) {
  auto p = encode_set(patch, ctx);
  TEST_ASSERT_TRUE(p.has_value());
  if (!p) return Packet22{};
  expect_well_formed(*p);
  TEST_ASSERT_EQUAL_HEX8(0x41, (*p)[1]);
  TEST_ASSERT_EQUAL_HEX8(0x01, (*p)[5]);
  return *p;
}

// Value bytes (offsets 8..20) outside the listed ones must be zero.
void expect_only(const Packet22& p, std::initializer_list<size_t> offsets) {
  for (size_t i = 8; i < 21; ++i) {
    bool listed = false;
    for (size_t o : offsets) listed = listed || o == i;
    if (!listed) TEST_ASSERT_EQUAL_HEX8_MESSAGE(0, p[i], "stray byte");
  }
}

}  // namespace

void test_connect_and_info_requests_are_well_formed() {
  ConnectPacket c = encode_connect_request();
  TEST_ASSERT_EQUAL_HEX8(0xFC, c[0]);
  TEST_ASSERT_EQUAL_HEX8(0x5A, c[1]);
  TEST_ASSERT_EQUAL_HEX8(0x02, c[4]);
  TEST_ASSERT_EQUAL_HEX8(checksum(c.data(), 7), c[7]);
  for (uint8_t t : {0x02, 0x03, 0x04, 0x05, 0x06, 0x09}) {
    Packet22 p = encode_info_request_raw(t);
    expect_well_formed(p);
    TEST_ASSERT_EQUAL_HEX8(t, p[5]);
  }
}

void test_each_field_sets_only_its_flag_and_byte() {
  for (const auto& e : kPowerMap) {
    SettingsPatch p;
    p.power = e.value;
    Packet22 b = set_of(p);
    TEST_ASSERT_EQUAL_HEX8(0x01, b[6]);
    TEST_ASSERT_EQUAL_HEX8(0x00, b[7]);
    TEST_ASSERT_EQUAL_HEX8(e.wire, b[8]);
    expect_only(b, {8});
  }
  for (const auto& e : kModeMap) {
    SettingsPatch p;
    p.mode = e.value;
    Packet22 b = set_of(p);
    TEST_ASSERT_EQUAL_HEX8(0x02, b[6]);
    TEST_ASSERT_EQUAL_HEX8(e.wire, b[9]);  // never adds the iSee offset
    expect_only(b, {9});
  }
  for (const auto& e : kFanMap) {
    SettingsPatch p;
    p.fan = e.value;
    Packet22 b = set_of(p);
    TEST_ASSERT_EQUAL_HEX8(0x08, b[6]);
    TEST_ASSERT_EQUAL_HEX8(e.wire, b[11]);
    expect_only(b, {11});
  }
  for (const auto& e : kVaneMap) {
    SettingsPatch p;
    p.vane = e.value;
    Packet22 b = set_of(p);
    TEST_ASSERT_EQUAL_HEX8(0x10, b[6]);
    TEST_ASSERT_EQUAL_HEX8(e.wire, b[12]);
    expect_only(b, {12});
  }
  for (const auto& e : kWideVaneMap) {
    SettingsPatch p;
    p.wide_vane = e.value;
    Packet22 b = set_of(p);
    TEST_ASSERT_EQUAL_HEX8(0x00, b[6]);
    TEST_ASSERT_EQUAL_HEX8(0x01, b[7]);
    TEST_ASSERT_EQUAL_HEX8(e.wire, b[18]);
    expect_only(b, {18});
    Packet22 adj = set_of(p, SetContext{false, true});
    TEST_ASSERT_EQUAL_HEX8(e.wire | 0x80, adj[18]);
  }
}

void test_adjustment_bit_only_on_wide_vane_byte() {
  SettingsPatch p;
  p.power = Power::On;
  p.fan = Fan::L1;
  Packet22 b = set_of(p, SetContext{true, true});
  TEST_ASSERT_EQUAL_HEX8(0x00, b[18]);
  TEST_ASSERT_EQUAL_HEX8(0x00, b[7]);
  expect_only(b, {8, 11});
}

void test_all_fields_together() {
  SettingsPatch p;
  p.power = Power::On;
  p.mode = Mode::Heat;
  p.setpoint_c = 20.0f;
  p.fan = Fan::L4;
  p.vane = Vane::P5;
  p.wide_vane = WideVane::Swing;
  Packet22 b = set_of(p, SetContext{false, true});
  TEST_ASSERT_EQUAL_HEX8(0x1F, b[6]);
  TEST_ASSERT_EQUAL_HEX8(0x01, b[7]);
  TEST_ASSERT_EQUAL_HEX8(0x01, b[8]);
  TEST_ASSERT_EQUAL_HEX8(0x01, b[9]);
  TEST_ASSERT_EQUAL_HEX8(11, b[10]);  // 31 - 20
  TEST_ASSERT_EQUAL_HEX8(0x06, b[11]);
  TEST_ASSERT_EQUAL_HEX8(0x05, b[12]);
  TEST_ASSERT_EQUAL_HEX8(0x8C, b[18]);
  TEST_ASSERT_EQUAL_HEX8(0x00, b[19]);
  TEST_ASSERT_EQUAL_HEX8(0x00, b[20]);
}

void test_empty_patch_sends_nothing() {
  TEST_ASSERT_FALSE(encode_set(SettingsPatch{}, SetContext{}).has_value());
  TEST_ASSERT_FALSE(
      encode_set(SettingsPatch{}, SetContext{true, true}).has_value());
}

// H-03: a bad value is rejected, never replaced by a default.
void test_unencodable_fields_reject_the_whole_patch() {
  SettingsPatch p;
  p.power = Power::On;
  p.mode = static_cast<Mode>(9);
  TEST_ASSERT_FALSE(encode_set(p, SetContext{}).has_value());

  SettingsPatch q;
  q.fan = static_cast<Fan>(200);
  TEST_ASSERT_FALSE(encode_set(q, SetContext{}).has_value());
  SettingsPatch r;
  r.vane = static_cast<Vane>(7);
  TEST_ASSERT_FALSE(encode_set(r, SetContext{}).has_value());
  SettingsPatch s;
  s.wide_vane = static_cast<WideVane>(7);
  TEST_ASSERT_FALSE(encode_set(s, SetContext{}).has_value());
  SettingsPatch t;
  t.power = static_cast<Power>(2);
  TEST_ASSERT_FALSE(encode_set(t, SetContext{}).has_value());
  SettingsPatch u;
  u.setpoint_c = kNaN;
  TEST_ASSERT_FALSE(encode_set(u, SetContext{}).has_value());
  TEST_ASSERT_FALSE(encode_set(u, SetContext{true, false}).has_value());
}

// Legacy: whole degrees at offset 10 only; extended: offset 19 only.
void test_setpoint_legacy_whole_degrees() {
  for (int c = 16; c <= 31; ++c) {
    SettingsPatch p;
    p.setpoint_c = static_cast<float>(c);
    Packet22 b = set_of(p);
    TEST_ASSERT_EQUAL_HEX8(0x04, b[6]);
    TEST_ASSERT_EQUAL_HEX8(31 - c, b[10]);
    TEST_ASSERT_EQUAL_HEX8(0x00, b[19]);
    expect_only(b, {10});
  }
}

// 22.9 sends 23, not 22 (legacy truncation bug); half rounds up.
void test_setpoint_legacy_rounds_half_up() {
  struct {
    float in;
    int want_c;
  } cases[] = {{22.9f, 23},  {22.5f, 23}, {22.49f, 22}, {22.1f, 22},
               {17.78f, 18}, {16.5f, 17}, {15.9f, 16},  {15.5f, 16},
               {15.0f, 16},  {0.0f, 16},  {31.4f, 31},  {31.5f, 31},
               {99.0f, 31},  {-5.0f, 16}};
  for (const auto& k : cases) {
    SettingsPatch p;
    p.setpoint_c = k.in;
    Packet22 b = set_of(p);
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(31 - k.want_c, b[10], "legacy byte");
  }
}

void test_setpoint_extended_half_degrees() {
  for (int half = 20; half <= 62; ++half) {
    SettingsPatch p;
    p.setpoint_c = static_cast<float>(half) / 2.0f;
    Packet22 b = set_of(p, SetContext{true, false});
    TEST_ASSERT_EQUAL_HEX8(0x04, b[6]);
    TEST_ASSERT_EQUAL_HEX8(0x00, b[10]);
    TEST_ASSERT_EQUAL_HEX8(half + 128, b[19]);
    expect_only(b, {19});
  }
  struct {
    float in;
    int want_half;
  } cases[] = {{22.9f, 46}, {22.25f, 45}, {22.24f, 44}, {9.0f, 20},
               {40.0f, 62}, {31.2f, 62},  {-1.0f, 20}};
  for (const auto& k : cases) {
    SettingsPatch p;
    p.setpoint_c = k.in;
    Packet22 b = set_of(p, SetContext{true, false});
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(k.want_half + 128, b[19], "extended byte");
  }
}

void test_setpoint_infinities_are_clamped() {
  const float inf = std::numeric_limits<float>::infinity();
  SettingsPatch hi;
  hi.setpoint_c = inf;
  TEST_ASSERT_EQUAL_HEX8(0, set_of(hi)[10]);
  SettingsPatch lo;
  lo.setpoint_c = -inf;
  TEST_ASSERT_EQUAL_HEX8(15, set_of(lo)[10]);
}

void test_remote_temp_every_half_degree() {
  for (int half = 20; half <= 82; ++half) {  // 10.0 .. 41.0
    const float t = static_cast<float>(half) / 2.0f;
    Packet22 b = encode_remote_temp(t);
    expect_well_formed(b);
    TEST_ASSERT_EQUAL_HEX8(0x41, b[1]);
    TEST_ASSERT_EQUAL_HEX8(0x07, b[5]);
    TEST_ASSERT_EQUAL_HEX8(0x01, b[6]);
    TEST_ASSERT_EQUAL_HEX8(3 + (half - 20), b[7]);
    TEST_ASSERT_EQUAL_HEX8(half + 128, b[8]);
    for (size_t i = 9; i < 21; ++i) TEST_ASSERT_EQUAL_HEX8(0, b[i]);
  }
}

void test_remote_temp_clamps_and_rounds() {
  struct {
    float in;
    int want_half;
  } cases[] = {{22.4f, 45}, {22.24f, 44}, {22.25f, 45}, {9.9f, 20},
               {0.0f, 20},  {-30.0f, 20}, {41.4f, 82},  {63.5f, 82},
               {1e9f, 82}};
  for (const auto& k : cases) {
    Packet22 b = encode_remote_temp(k.in);
    TEST_ASSERT_EQUAL_HEX8(0x01, b[6]);
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(3 + (k.want_half - 20), b[7], "byte 7");
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(k.want_half + 128, b[8], "byte 8");
  }
}

// nullopt and NaN both revert to the unit's own sensor.
void test_remote_temp_disable() {
  const Packet22 disabled[] = {encode_remote_temp(std::nullopt),
                               encode_remote_temp(kNaN)};
  for (const Packet22& b : disabled) {
    expect_well_formed(b);
    TEST_ASSERT_EQUAL_HEX8(0x07, b[5]);
    TEST_ASSERT_EQUAL_HEX8(0x00, b[6]);
    TEST_ASSERT_EQUAL_HEX8(0x00, b[7]);
    TEST_ASSERT_EQUAL_HEX8(0x80, b[8]);
  }
}

void run_encode_tests() {
  RUN_TEST(test_connect_and_info_requests_are_well_formed);
  RUN_TEST(test_each_field_sets_only_its_flag_and_byte);
  RUN_TEST(test_adjustment_bit_only_on_wide_vane_byte);
  RUN_TEST(test_all_fields_together);
  RUN_TEST(test_empty_patch_sends_nothing);
  RUN_TEST(test_unencodable_fields_reject_the_whole_patch);
  RUN_TEST(test_setpoint_legacy_whole_degrees);
  RUN_TEST(test_setpoint_legacy_rounds_half_up);
  RUN_TEST(test_setpoint_extended_half_degrees);
  RUN_TEST(test_setpoint_infinities_are_clamped);
  RUN_TEST(test_remote_temp_every_half_degree);
  RUN_TEST(test_remote_temp_clamps_and_rounds);
  RUN_TEST(test_remote_temp_disable);
}
