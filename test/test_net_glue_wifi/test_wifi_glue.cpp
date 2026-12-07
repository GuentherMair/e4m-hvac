#include <unity.h>

#include "e4m/net/naming.hpp"
#include "e4m/net/rssi_throttle.hpp"
#include "e4m/net/start.hpp"
#include "e4m/net/wifi_reason.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/types.hpp"

using namespace e4m;
using namespace e4m::net;

void setUp() {}
void tearDown() {}

namespace {

struct ReasonCase {
  uint16_t reason;
  bool was_up;
  NetDownReason expect;
};

void test_reason_table() {
  const ReasonCase table[] = {
      {202, false, NetDownReason::AuthFail},  // AUTH_FAIL
      {204, false, NetDownReason::AuthFail},  // HANDSHAKE_TIMEOUT
      {15, false, NetDownReason::AuthFail},   // 4WAY_HANDSHAKE_TIMEOUT
      {14, false, NetDownReason::AuthFail},   // MIC_FAILURE
      {2, false, NetDownReason::AuthFail},    // AUTH_EXPIRE
      {201, false, NetDownReason::NoAp},      // NO_AP_FOUND
      {210, false, NetDownReason::NoAp},
      {211, false, NetDownReason::NoAp},
      {212, false, NetDownReason::NoAp},
      {200, false, NetDownReason::LinkLost},  // BEACON_TIMEOUT
      {203, false, NetDownReason::Other},     // ASSOC_FAIL
      {205, false, NetDownReason::Other},     // CONNECTION_FAIL
      {1, false, NetDownReason::Other},
      {0, false, NetDownReason::Other},
      {65535, false, NetDownReason::Other},
      // A link that worked and dropped is always "lost".
      {202, true, NetDownReason::LinkLost},
      {201, true, NetDownReason::LinkLost},
      {15, true, NetDownReason::LinkLost},
      {3, true, NetDownReason::LinkLost},
      {200, true, NetDownReason::LinkLost},
      {0, true, NetDownReason::LinkLost},
  };
  for (const ReasonCase& c : table) {
    TEST_ASSERT_EQUAL_INT_MESSAGE(static_cast<int>(c.expect),
                                  static_cast<int>(map_disconnect_reason(
                                      c.reason, c.was_up)),
                                  "reason mapping");
  }
}

void test_local_leave_is_only_assoc_leave() {
  TEST_ASSERT_TRUE(is_local_leave(8));
  for (uint16_t r : {0, 1, 2, 3, 7, 9, 200, 201, 202}) {
    TEST_ASSERT_FALSE(is_local_leave(r));
  }
}

// Only a failure caused by the planned restart stopping the driver is
// expected; everything else stays an error.
void test_driver_failure_severity_table() {
  struct Case {
    bool restart_planned;
    bool driver_stopped;
    DriverFailureLevel expect;
  };
  const Case table[] = {
      {true, true, DriverFailureLevel::Warn},
      {true, false, DriverFailureLevel::Error},   // a real fault, even now
      {false, true, DriverFailureLevel::Error},   // stopped, but not by us
      {false, false, DriverFailureLevel::Error},
  };
  for (const Case& c : table) {
    TEST_ASSERT_EQUAL_INT(static_cast<int>(c.expect),
                          static_cast<int>(driver_failure_level(
                              c.restart_planned, c.driver_stopped)));
  }
}

// The glue start header is public: no IDF type may leak into it.
void test_start_header_is_pure() {
  Deps d;
  TEST_ASSERT_NULL(d.settings);
  TEST_ASSERT_NULL(d.guard.lock);
  TEST_ASSERT_NULL(d.guard.unlock);
}

constexpr uint64_t kSec = 1000000;

void test_rssi_first_sample_is_reported() {
  RssiThrottle t;
  TEST_ASSERT_TRUE(t.offer(-60, 0));
}

void test_rssi_small_change_is_not_reported() {
  RssiThrottle t;
  t.note(-60, 0);
  TEST_ASSERT_FALSE(t.offer(-64, 100 * kSec));  // 4 dB
  TEST_ASSERT_FALSE(t.offer(-56, 100 * kSec));
  TEST_ASSERT_FALSE(t.offer(-60, 100 * kSec));
}

void test_rssi_five_db_boundary_after_gap() {
  RssiThrottle t;
  t.note(-60, 0);
  TEST_ASSERT_TRUE(t.offer(-65, 10 * kSec));  // exactly 5 dB, exactly 10 s
  TEST_ASSERT_FALSE(t.offer(-70, 10 * kSec + 9 * kSec + 999999));
  TEST_ASSERT_TRUE(t.offer(-70, 20 * kSec));
}

void test_rssi_gap_limits_rate() {
  RssiThrottle t;
  t.note(-60, 0);
  TEST_ASSERT_FALSE(t.offer(-80, 10 * kSec - 1));  // big change, too early
  TEST_ASSERT_TRUE(t.offer(-80, 10 * kSec));
  TEST_ASSERT_FALSE(t.offer(-50, 11 * kSec));  // big change, too early
}

void test_rssi_reference_is_last_reported_not_last_seen() {
  RssiThrottle t;
  t.note(-60, 0);
  TEST_ASSERT_FALSE(t.offer(-63, 20 * kSec));
  TEST_ASSERT_FALSE(t.offer(-64, 30 * kSec));  // 4 dB from -60, not 1
  TEST_ASSERT_TRUE(t.offer(-65, 40 * kSec));
}

void test_rssi_reset_reports_next_sample() {
  RssiThrottle t;
  t.note(-60, 0);
  t.reset();
  TEST_ASSERT_TRUE(t.offer(-60, 1));
}

void test_rssi_extreme_values_do_not_overflow() {
  RssiThrottle t;
  t.note(127, 0);
  TEST_ASSERT_TRUE(t.offer(-128, 10 * kSec));
}

}  // namespace

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_reason_table);
  RUN_TEST(test_local_leave_is_only_assoc_leave);
  RUN_TEST(test_driver_failure_severity_table);
  RUN_TEST(test_start_header_is_pure);
  RUN_TEST(test_rssi_first_sample_is_reported);
  RUN_TEST(test_rssi_small_change_is_not_reported);
  RUN_TEST(test_rssi_five_db_boundary_after_gap);
  RUN_TEST(test_rssi_gap_limits_rate);
  RUN_TEST(test_rssi_reference_is_last_reported_not_last_seen);
  RUN_TEST(test_rssi_reset_reports_next_sample);
  RUN_TEST(test_rssi_extreme_values_do_not_overflow);
  return UNITY_END();
}
