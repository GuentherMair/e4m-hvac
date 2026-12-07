#include <unity.h>

#include <cstdint>
#include <initializer_list>

#include "e4m/status_led/derive.hpp"
#include "e4m/status_led/state.hpp"

using e4m::status_led::derive_states;
using e4m::status_led::Inputs;
using e4m::status_led::State;
using e4m::status_led::StateSet;

namespace {

StateSet set_of(std::initializer_list<State> states) {
  StateSet s;
  for (State st : states) s = s.with(st);
  return s;
}

void expect(const Inputs& in, std::initializer_list<State> want) {
  TEST_ASSERT_EQUAL_UINT8(set_of(want).bits(), derive_states(in).bits());
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_boot_shows_wifi_connecting_only() {
  expect(Inputs{}, {State::WifiConnecting});
}

void test_wifi_up_hvac_down() {
  Inputs in;
  in.sta_up = true;
  expect(in, {State::HvacLinkDown});
}

void test_everything_up() {
  Inputs in;
  in.sta_up = true;
  in.hvac_up = true;
  expect(in, {State::AllUp});
}

void test_mqtt_counts_only_when_expected() {
  Inputs in;
  in.sta_up = true;
  in.hvac_up = true;
  in.mqtt_expected = true;
  expect(in, {});
  in.mqtt_up = true;
  expect(in, {State::AllUp});
  in.mqtt_expected = false;
  in.mqtt_up = false;
  expect(in, {State::AllUp});
}

void test_wifi_not_expected_counts_as_up() {
  Inputs in;
  in.wifi_expected = false;
  expect(in, {State::HvacLinkDown});
  in.hvac_up = true;
  expect(in, {State::AllUp});
}

void test_hvac_link_loss_after_all_up() {
  Inputs in;
  in.sta_up = true;
  in.hvac_up = true;
  in.hvac_up = false;
  expect(in, {State::HvacLinkDown});
}

void test_auth_failure_is_error_not_connecting() {
  Inputs in;
  in.auth_failed = true;
  expect(in, {State::Error});
  in.hvac_up = true;
  expect(in, {State::Error});
}

void test_setup_ota_reset_are_independent_bits() {
  Inputs in;
  in.setup = true;
  expect(in, {State::SetupMode, State::WifiConnecting});
  in.ota = true;
  expect(in, {State::OtaInProgress, State::SetupMode, State::WifiConnecting});
  in.reset_armed = true;
  expect(in, {State::OtaInProgress, State::ResetArmed, State::SetupMode,
              State::WifiConnecting});
}

void test_external_states_are_or_ed_in() {
  Inputs in;
  in.sta_up = true;
  in.hvac_up = true;
  in.external = set_of({State::Error});
  expect(in, {State::AllUp, State::Error});
}

// A latched fault (failed factory reset, safe mode) must not be hidden by
// an otherwise healthy device.
void test_fault_shows_error_over_all_up() {
  Inputs in;
  in.sta_up = true;
  in.hvac_up = true;
  in.fault = true;
  expect(in, {State::Error});
}

void test_fault_hides_hvac_link_down() {
  Inputs in;
  in.sta_up = true;
  in.fault = true;
  expect(in, {State::Error});
}

void test_fault_keeps_the_higher_priority_states() {
  Inputs in;
  in.fault = true;
  in.setup = true;
  in.ota = true;
  expect(in, {State::OtaInProgress, State::SetupMode, State::WifiConnecting,
              State::Error});
}

void test_fault_alone_without_wifi_expected() {
  Inputs in;
  in.wifi_expected = false;
  in.fault = true;
  expect(in, {State::Error});
}

void test_every_combination_keeps_its_invariants() {
  for (uint32_t bits = 0; bits < (1u << 10); ++bits) {
    Inputs in;
    in.wifi_expected = bits & 1;
    in.mqtt_expected = bits & 2;
    in.sta_up = bits & 4;
    in.auth_failed = bits & 8;
    in.hvac_up = bits & 16;
    in.mqtt_up = bits & 32;
    in.setup = bits & 64;
    in.ota = bits & 128;
    in.reset_armed = bits & 256;
    in.fault = bits & 512;
    const StateSet s = derive_states(in);

    if (s.has(State::WifiConnecting)) {
      TEST_ASSERT_TRUE(in.wifi_expected && !in.sta_up && !in.auth_failed);
    }
    if (s.has(State::AllUp)) {
      TEST_ASSERT_TRUE(in.hvac_up && (in.sta_up || !in.wifi_expected));
      TEST_ASSERT_TRUE(in.mqtt_up || !in.mqtt_expected);
    }
    if (s.has(State::HvacLinkDown)) {
      TEST_ASSERT_FALSE(in.hvac_up);
      TEST_ASSERT_TRUE(in.sta_up || !in.wifi_expected);
    }
    TEST_ASSERT_EQUAL(in.auth_failed || in.fault, s.has(State::Error));
    if (in.fault) {
      TEST_ASSERT_FALSE(s.has(State::AllUp) || s.has(State::HvacLinkDown));
    }
    TEST_ASSERT_EQUAL(in.setup, s.has(State::SetupMode));
    TEST_ASSERT_EQUAL(in.ota, s.has(State::OtaInProgress));
    TEST_ASSERT_EQUAL(in.reset_armed, s.has(State::ResetArmed));
    // AllUp and HvacLinkDown are exclusive.
    TEST_ASSERT_FALSE(s.has(State::AllUp) && s.has(State::HvacLinkDown));
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_boot_shows_wifi_connecting_only);
  RUN_TEST(test_wifi_up_hvac_down);
  RUN_TEST(test_everything_up);
  RUN_TEST(test_mqtt_counts_only_when_expected);
  RUN_TEST(test_wifi_not_expected_counts_as_up);
  RUN_TEST(test_hvac_link_loss_after_all_up);
  RUN_TEST(test_auth_failure_is_error_not_connecting);
  RUN_TEST(test_setup_ota_reset_are_independent_bits);
  RUN_TEST(test_external_states_are_or_ed_in);
  RUN_TEST(test_fault_shows_error_over_all_up);
  RUN_TEST(test_fault_hides_hvac_link_down);
  RUN_TEST(test_fault_keeps_the_higher_priority_states);
  RUN_TEST(test_fault_alone_without_wifi_expected);
  RUN_TEST(test_every_combination_keeps_its_invariants);
  return UNITY_END();
}
