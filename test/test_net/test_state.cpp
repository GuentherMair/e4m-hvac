#include <unity.h>

#include <string>

#include "e4m/net/net_state.hpp"
#include "e4m/ports.hpp"
#include "e4m/types.hpp"
#include "net_rig.hpp"
#include "suites.hpp"

using namespace nettest;
using State = NetStateMachine::State;

namespace {

// ---------------------------------------------------------------- boot

void test_boot_without_creds_and_admin_opens_setup_ap_only() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);

  TEST_ASSERT_EQUAL(State::SetupAp, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StartSta));
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));
  const auto* ap = r.wifi.last(W::StartAp);
  TEST_ASSERT_EQUAL_STRING("HVAC-ABCDEF", ap->ssid.c_str());
  TEST_ASSERT_EQUAL_STRING("246f28abcdef", ap->psk.c_str());
  TEST_ASSERT_EQUAL_UINT8(0, ap->channel);
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApUp));
  const auto* sm = r.sink.last(S::SetupMode);
  TEST_ASSERT_TRUE(sm->active);
  TEST_ASSERT_EQUAL_UINT64(10 * kMin, sm->expires_at_us);
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(10 * kMin, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL_UINT64(10 * kMin, r.net.next_due_us());
}

// --------------------------------------------------- first-boot window

void test_first_boot_window_closes_at_exactly_ten_minutes() {
  Rig r;
  r.clock.advance_us(7 * kSec);  // counts from the boot, not from zero
  r.net.on_boot(no_creds(false), kMac);
  const uint64_t end = 7 * kSec + 10 * kMin;

  r.advance(10 * kMin - 1);
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(end, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::SetupMode));

  r.advance(1);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(0, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL_UINT32(2, r.n(S::SetupMode));
  TEST_ASSERT_FALSE(r.sink.last(S::SetupMode)->active);
  TEST_ASSERT_EQUAL_UINT64(0, r.sink.last(S::SetupMode)->expires_at_us);
  TEST_ASSERT_EQUAL_UINT64(end, r.sink.last(S::SetupMode)->at_us);
  // Unclaimed: the AP stays so the owner can still reach the device.
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL(State::SetupAp, r.net.state());
  TEST_ASSERT_EQUAL_UINT64(kNever, r.net.next_due_us());

  r.advance(1);
  TEST_ASSERT_FALSE(r.net.setup_active());
  r.advance(30 * 24 * 60 * kMin);  // and it never comes back by itself
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopAp));
  TEST_ASSERT_EQUAL_UINT32(2, r.n(S::SetupMode));
}

void test_late_tick_after_the_window_still_reads_as_closed() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.clock.advance_us(10 * kMin);  // no tick yet
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(0, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::NotInSetupMode,
                    r.net.request_scan());
  TEST_ASSERT_FALSE(r.net.on_setup_saved(creds(true)));
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StartSta));
}

void test_closed_first_boot_window_refuses_scan_and_setup_saves() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(10 * kMin);
  const size_t cmds = r.wifi.log.size();
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::NotInSetupMode,
                    r.net.request_scan());
  TEST_ASSERT_FALSE(r.net.on_setup_saved({"evil", "password123", true}));
  TEST_ASSERT_EQUAL_UINT32(cmds, r.wifi.log.size());
  TEST_ASSERT_FALSE(r.net.has_sta_creds());
}

void test_button_reopens_an_expired_first_boot_window() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(60 * kMin);
  const uint64_t t0 = r.now();
  r.net.on_button_setup();
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(t0 + 10 * kMin, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL_UINT64(t0 + 10 * kMin,
                           r.sink.last(S::SetupMode)->expires_at_us);
  r.advance(10 * kMin - 1);
  TEST_ASSERT_TRUE(r.net.setup_active());
  r.advance(1);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));  // never restarted
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopAp));
}

void test_button_during_the_first_boot_window_extends_it() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(9 * kMin);
  r.net.on_button_setup();
  TEST_ASSERT_EQUAL_UINT64(19 * kMin, r.net.setup_expires_at_us());
  r.advance(10 * kMin - 1);
  TEST_ASSERT_TRUE(r.net.setup_active());
  r.advance(1);
  TEST_ASSERT_FALSE(r.net.setup_active());
}

void test_reboot_rearms_the_first_boot_window() {
  const NetConfig cases[] = {no_creds(false), creds(false)};
  for (const auto& cfg : cases) {
    Rig before;
    before.net.on_boot(cfg, kMac);
    before.advance(10 * kMin);
    TEST_ASSERT_FALSE(before.net.setup_active());

    Rig after;  // power cycle: a fresh machine, the same stored settings
    after.net.on_boot(cfg, kMac);
    TEST_ASSERT_TRUE(after.net.setup_active());
    TEST_ASSERT_EQUAL_UINT64(10 * kMin, after.net.setup_expires_at_us());
  }
}

void test_unclaimed_with_creds_keeps_the_ap_after_the_window() {
  Rig r;
  r.net.on_boot(creds(false), kMac);
  r.connect_ok();
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(10 * kMin);
  TEST_ASSERT_TRUE(r.net.sta_up());
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL(State::ApSta, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(S::ApDown));
}

void test_unclaimed_escalation_ap_outlives_window_and_recovery() {
  Rig r;
  r.net.on_boot(creds(false), kMac);
  r.run_failing(11 * kMin, NetDownReason::NoAp);
  TEST_ASSERT_TRUE(r.net.ap_escalated());
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.connect_ok();  // escalation ends, but nobody owns the device yet
  TEST_ASSERT_FALSE(r.net.ap_escalated());
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopAp));
}

// 2^32 ms and 2^63 us: boot and button windows straddle both wrap points.
void test_first_boot_window_across_clock_boundaries() {
  const uint64_t edges[] = {(1ull << 32) * 1000ull, 1ull << 63};
  for (const uint64_t edge : edges) {
    for (const uint64_t before : {10 * kMin, 5 * kMin, uint64_t{1}}) {
      Rig r;
      r.clock.advance_us(edge - before);
      r.net.on_boot(no_creds(false), kMac);
      r.advance(10 * kMin - 1);
      TEST_ASSERT_TRUE(r.net.setup_active());
      r.advance(1);
      TEST_ASSERT_FALSE(r.net.setup_active());
      r.net.on_button_setup();
      r.advance(10 * kMin - 1);
      TEST_ASSERT_TRUE(r.net.setup_active());
      r.advance(1);
      TEST_ASSERT_FALSE(r.net.setup_active());
      TEST_ASSERT_TRUE(r.net.ap_on());
    }
  }
}

void test_setup_save_does_not_extend_the_first_boot_window() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(10 * kMin - 5 * kSec);
  TEST_ASSERT_TRUE(r.net.on_setup_saved(creds(true)));
  TEST_ASSERT_EQUAL_UINT64(10 * kMin, r.net.setup_expires_at_us());
  r.advance(5 * kSec);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());  // the save's connect attempt is pending
  TEST_ASSERT_TRUE(r.net.connect_outstanding());
}

// ---------------------------------------- save shortly before the window ends

// A claimed device whose setup was saved 5 s before the window closed.
void save_late(Rig& r, const NetConfig& cfg = creds(true)) {
  r.net.on_boot(no_creds(false), kMac);
  r.advance(10 * kMin - 5 * kSec);
  TEST_ASSERT_TRUE(r.net.on_setup_saved(cfg));
}

void test_late_save_keeps_the_ap_but_not_setup_mode_until_up_plus_grace() {
  Rig r;
  save_late(r);
  r.advance(8 * kSec);  // 3 s after the window
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(0, r.net.setup_expires_at_us());
  TEST_ASSERT_FALSE(r.sink.last(S::SetupMode)->active);
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::NotInSetupMode,
                    r.net.request_scan());
  TEST_ASSERT_FALSE(r.net.on_setup_saved({"evil", "password123", true}));

  r.connect_ok();
  r.advance(15 * kSec - 1);
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopAp));
  TEST_ASSERT_EQUAL_UINT64(r.now() + 1, r.net.next_due_us());
  r.advance(1);
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApDown));
  TEST_ASSERT_EQUAL_UINT64(kNever, r.net.next_due_us());
}

void test_late_save_with_a_wrong_password_drops_the_ap_when_it_fails() {
  Rig r;
  save_late(r, {"home", "wrongpass1", true});
  r.advance(7 * kSec);
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.net.on_sta_disconnected(NetDownReason::AuthFail);
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL(NetDownReason::AuthFail, *r.net.last_down_reason());
  // The usual recovery stays: retries, then the escalation AP.
  r.run_failing(5 * kMin, NetDownReason::AuthFail);
  TEST_ASSERT_TRUE(r.net.ap_escalated());
  TEST_ASSERT_TRUE(r.net.ap_on());
}

void test_late_save_that_times_out_drops_the_ap_after_the_attempt() {
  Rig r;
  save_late(r);
  r.advance(20 * kSec - 1);
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(1);  // no driver event: the connect timeout gives up
  TEST_ASSERT_FALSE(r.net.ap_on());
  r.advance(1 * kSec);  // the retry does not bring it back
  TEST_ASSERT_TRUE(r.net.connect_outstanding());
  TEST_ASSERT_FALSE(r.net.ap_on());
}

void test_failed_save_inside_the_window_holds_nothing_afterwards() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(9 * kMin);
  r.net.on_setup_saved({"home", "wrongpass1", true});
  r.net.on_sta_disconnected(NetDownReason::AuthFail);
  TEST_ASSERT_TRUE(r.net.ap_on());  // the window is still open
  r.run_failing(1 * kMin, NetDownReason::AuthFail);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_FALSE(r.net.ap_escalated());
  TEST_ASSERT_FALSE(r.net.ap_on());
}

void test_save_that_connects_just_before_the_end_still_gets_the_grace() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(10 * kMin - 10 * kSec);
  r.net.on_setup_saved(creds(true));
  r.advance(5 * kSec);
  r.connect_ok();  // 5 s left in the window
  const uint64_t up_at = r.now();
  r.advance(5 * kSec);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(up_at + 15 * kSec - r.now() - 1);
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(1);
  TEST_ASSERT_FALSE(r.net.ap_on());
}

void test_late_save_of_the_current_credentials_still_gets_the_grace() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  r.net.on_button_setup();
  r.advance(10 * kMin - 5 * kSec);
  const uint64_t saved_at = r.now();
  r.net.on_setup_saved(creds(true));  // only the device name changed
  r.advance(15 * kSec - 1);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(1);
  TEST_ASSERT_EQUAL_UINT64(saved_at + 15 * kSec, r.now());
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartSta));
}

void test_late_save_hold_follows_a_newer_config() {
  Rig r;
  save_late(r);
  r.advance(8 * kSec);
  r.net.on_config_changed({"other-net", "password456", true});
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.net.on_sta_disconnected(NetDownReason::NoAp);
  TEST_ASSERT_FALSE(r.net.ap_on());
}

void test_button_during_a_held_ap_opens_a_normal_window() {
  Rig r;
  save_late(r);
  r.advance(8 * kSec);
  r.net.on_button_setup();
  r.connect_ok();
  r.advance(1 * kMin);
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(10 * kMin);
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));
}

void test_boot_without_creds_but_with_admin_keeps_ap_without_setup_mode() {
  Rig r;
  r.net.on_boot(no_creds(true), kMac);
  TEST_ASSERT_EQUAL(State::SetupAp, r.net.state());
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_FALSE(r.net.setup_active());  // unauthenticated routes closed
  TEST_ASSERT_FALSE(r.sink.last(S::SetupMode)->active);
  r.advance(60 * kMin);
  TEST_ASSERT_TRUE(r.net.ap_on());
}

void test_boot_with_creds_starts_sta_only() {
  Rig r;
  r.clock.advance_us(1000 * kSec);  // boot at a non-zero time
  r.net.on_boot(creds(), kMac);

  TEST_ASSERT_EQUAL(State::StaConnecting, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartSta));
  TEST_ASSERT_EQUAL_STRING("home", r.wifi.last(W::StartSta)->ssid.c_str());
  TEST_ASSERT_EQUAL_STRING("secret123", r.wifi.last(W::StartSta)->psk.c_str());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StartAp));
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_FALSE(r.sink.last(S::SetupMode)->active);
  TEST_ASSERT_EQUAL_UINT64(1020 * kSec, r.net.next_due_us());  // connect timeout
}

void test_boot_with_creds_but_no_admin_runs_apsta_in_setup_mode() {
  Rig r;
  r.net.on_boot(creds(false), kMac);
  TEST_ASSERT_EQUAL(State::ApSta, r.net.state());
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartSta));
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));
}

void test_invalid_credentials_count_as_missing() {
  const std::string long_ssid(33, 'x');
  const NetConfig cases[] = {
      {"home", "short", true},           // PSK 5 chars
      {"home", "1234567", true},         // PSK 7 chars
      {long_ssid, "secret123", true},    // SSID too long
      {"", "secret123", true},           // no SSID
  };
  for (const auto& c : cases) {
    Rig r;
    r.net.on_boot(c, kMac);
    TEST_ASSERT_EQUAL(State::SetupAp, r.net.state());
    TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StartSta));
  }
  Rig open_net;  // empty PSK = open network is valid
  open_net.net.on_boot({"cafe", "", true}, kMac);
  TEST_ASSERT_EQUAL(State::StaConnecting, open_net.net.state());
}

void test_inputs_before_boot_and_second_boot_are_ignored() {
  Rig r;
  r.net.on_got_ip(kIp, -50);
  r.net.on_sta_disconnected(NetDownReason::AuthFail);
  r.net.on_button_setup();
  r.net.on_sta_connected();
  r.net.tick();
  TEST_ASSERT_EQUAL(State::Boot, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(0, r.wifi.log.size());
  TEST_ASSERT_EQUAL_UINT32(0, r.sink.log.size());
  TEST_ASSERT_EQUAL_UINT64(kNever, r.net.next_due_us());

  r.net.on_boot(creds(), kMac);
  const size_t cmds = r.wifi.log.size();
  r.net.on_boot(no_creds(false), kMac);
  TEST_ASSERT_EQUAL(State::StaConnecting, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(cmds, r.wifi.log.size());
}

// ----------------------------------------------------------- connecting

void test_connect_success_reaches_sta_up_once() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(1 * kSec);
  r.net.on_sta_connected();
  TEST_ASSERT_EQUAL(State::StaConnecting, r.net.state());  // no IP yet
  r.advance(1 * kSec);
  r.net.on_got_ip(kIp, -55);

  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
  TEST_ASSERT_TRUE(r.net.sta_up());
  TEST_ASSERT_FALSE(r.net.connect_outstanding());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::StaUp));
  TEST_ASSERT_EQUAL_UINT32(kIp, r.sink.last(S::StaUp)->ip4);
  TEST_ASSERT_EQUAL_INT8(-55, r.sink.last(S::StaUp)->rssi);
  TEST_ASSERT_EQUAL_UINT64(kNever, r.net.next_due_us());

  const size_t cmds = r.wifi.log.size(), events = r.sink.log.size();
  r.advance(60 * kMin);
  TEST_ASSERT_EQUAL_UINT32(cmds, r.wifi.log.size());
  TEST_ASSERT_EQUAL_UINT32(events, r.sink.log.size());
}

void test_auth_failure_is_reported_distinctly_from_no_ap() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(2 * kSec);
  r.net.on_sta_disconnected(NetDownReason::AuthFail);
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::StaDown));
  TEST_ASSERT_EQUAL(NetDownReason::AuthFail, r.sink.last(S::StaDown)->reason);
  TEST_ASSERT_EQUAL_UINT64(2 * kSec, r.sink.last(S::StaDown)->at_us);
  TEST_ASSERT_EQUAL(NetDownReason::AuthFail, *r.net.last_down_reason());
  TEST_ASSERT_EQUAL_UINT64(3 * kSec, r.net.next_due_us());  // 1 s backoff

  r.advance(1 * kSec);
  TEST_ASSERT_EQUAL_UINT32(2, r.n(W::StartSta));
  r.net.on_sta_disconnected(NetDownReason::AuthFail);
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::StaDown));  // same reason: not repeated
  TEST_ASSERT_EQUAL_UINT64(5 * kSec, r.net.next_due_us());  // 2 s

  r.advance(2 * kSec);
  r.net.on_sta_disconnected(NetDownReason::NoAp);
  TEST_ASSERT_EQUAL_UINT32(2, r.n(S::StaDown));
  TEST_ASSERT_EQUAL(NetDownReason::NoAp, r.sink.last(S::StaDown)->reason);
}

void test_backoff_sequence_1_2_4_8_16_30_30_30_30() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  for (int i = 0; i < 9; ++i) {
    r.net.on_sta_disconnected(NetDownReason::NoAp);
    r.advance_to_next_due();
  }
  const uint64_t expected_s[] = {0, 1, 3, 7, 15, 31, 61, 91, 121, 151};
  const auto starts = r.wifi.times(W::StartSta);
  TEST_ASSERT_EQUAL_UINT32(10, starts.size());
  for (size_t i = 0; i < starts.size(); ++i)
    TEST_ASSERT_EQUAL_UINT64(expected_s[i] * kSec, starts[i]);
}

void test_backoff_jitter_applies_to_retry_delay() {
  {
    Rig r;
    r.rng.set_constant(0);  // -20 %
    r.net.on_boot(creds(), kMac);
    r.net.on_sta_disconnected(NetDownReason::NoAp);
    TEST_ASSERT_EQUAL_UINT64(800000, r.net.next_due_us());
  }
  {
    Rig r;
    r.rng.set_constant(400);  // +20 %
    r.net.on_boot(creds(), kMac);
    r.net.on_sta_disconnected(NetDownReason::NoAp);
    TEST_ASSERT_EQUAL_UINT64(1200000, r.net.next_due_us());
  }
}

void test_connect_timeout_cancels_attempt_before_retrying() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(20 * kSec - 1);
  TEST_ASSERT_TRUE(r.net.connect_outstanding());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopSta));
  r.advance(1);
  // Never associated: reported like a missing AP.
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StopSta));
  TEST_ASSERT_FALSE(r.net.connect_outstanding());
  TEST_ASSERT_EQUAL(NetDownReason::NoAp, r.sink.last(S::StaDown)->reason);
  r.advance(1 * kSec);
  TEST_ASSERT_EQUAL_UINT32(2, r.n(W::StartSta));
  // Start, Stop, Start: never two connects without a cancel in between.
  TEST_ASSERT_EQUAL(W::StartSta, r.wifi.log[0].kind);
  TEST_ASSERT_EQUAL(W::StopSta, r.wifi.log[1].kind);
  TEST_ASSERT_EQUAL(W::StartSta, r.wifi.log[2].kind);
}

void test_connect_timeout_after_association_means_no_ip() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(1 * kSec);
  r.net.on_sta_connected();
  r.advance(30 * kSec);
  TEST_ASSERT_EQUAL(NetDownReason::Other, r.sink.last(S::StaDown)->reason);
  TEST_ASSERT_FALSE(r.net.sta_up());
  TEST_ASSERT_EQUAL(State::StaConnecting, r.net.state());  // no AP, no reboot
}

void test_link_loss_reconnects_immediately_and_backoff_restarts() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  for (int i = 0; i < 3; ++i) {  // 1, 2, 4 s of backoff accumulated
    r.net.on_sta_disconnected(NetDownReason::NoAp);
    r.advance_to_next_due();
  }
  r.connect_ok();
  TEST_ASSERT_TRUE(r.net.sta_up());
  r.advance(100 * kSec);

  const size_t starts = r.n(W::StartSta);
  r.net.on_sta_disconnected(NetDownReason::LinkLost);
  TEST_ASSERT_FALSE(r.net.sta_up());
  TEST_ASSERT_EQUAL(NetDownReason::LinkLost, r.sink.last(S::StaDown)->reason);
  TEST_ASSERT_EQUAL_UINT32(starts + 1, r.n(W::StartSta));  // immediate
  TEST_ASSERT_EQUAL_UINT64(r.now(), r.wifi.last(W::StartSta)->at_us);
  TEST_ASSERT_EQUAL(State::StaConnecting, r.net.state());

  r.net.on_sta_disconnected(NetDownReason::NoAp);
  TEST_ASSERT_EQUAL_UINT64(r.now() + 1 * kSec, r.net.next_due_us());  // reset
  r.connect_ok();
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(2, r.n(S::StaUp));
}

void test_link_loss_keeps_reported_reason_from_driver() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  r.net.on_sta_disconnected(NetDownReason::AuthFail);  // password changed
  TEST_ASSERT_EQUAL(NetDownReason::AuthFail, r.sink.last(S::StaDown)->reason);
}

void test_repeated_link_losses_always_reconnect_immediately() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  for (int i = 0; i < 5; ++i) {
    const size_t before = r.n(W::StartSta);
    r.advance(10 * kSec);
    r.net.on_sta_disconnected(NetDownReason::LinkLost);
    TEST_ASSERT_EQUAL_UINT32(before + 1, r.n(W::StartSta));
    r.connect_ok();
  }
}

void test_stale_and_duplicate_events_are_ignored() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  // Disconnect while waiting for the retry must not re-schedule it.
  r.net.on_sta_disconnected(NetDownReason::NoAp);
  const uint64_t due = r.net.next_due_us();
  r.net.on_sta_disconnected(NetDownReason::NoAp);
  r.net.on_sta_disconnected(NetDownReason::AuthFail);
  TEST_ASSERT_EQUAL_UINT64(due, r.net.next_due_us());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::StaDown));
  // got_ip without an attempt in flight (e.g. after a cancel) is stale.
  r.net.on_got_ip(kIp, -40);
  TEST_ASSERT_FALSE(r.net.sta_up());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(S::StaUp));

  r.connect_ok();
  r.net.on_got_ip(kIp, -41);  // renewal, same address
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::StaUp));
  r.net.on_got_ip(kIp + 1, -41);  // new address
  TEST_ASSERT_EQUAL_UINT32(2, r.n(S::StaUp));
  TEST_ASSERT_EQUAL_UINT32(kIp + 1, r.sink.last(S::StaUp)->ip4);
  r.net.on_sta_connected();  // late association event while up
  TEST_ASSERT_TRUE(r.net.sta_up());
}

// ------------------------------------------------------------ escalation

void test_five_minutes_of_failing_sta_open_the_ap_but_not_setup_mode() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(5 * kMin - 1);  // only timeouts, no driver events at all
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StartAp));
  r.advance(1);

  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_TRUE(r.net.ap_escalated());
  TEST_ASSERT_EQUAL(State::ApSta, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));
  TEST_ASSERT_EQUAL_UINT64(5 * kMin, r.wifi.last(W::StartAp)->at_us);
  TEST_ASSERT_EQUAL_STRING("HVAC-ABCDEF", r.wifi.last(W::StartAp)->ssid.c_str());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApUp));
  // Radio access alone does not open the unauthenticated setup routes.
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::SetupMode));  // only the boot report

  // STA keeps retrying while the AP is up.
  const size_t starts = r.n(W::StartSta);
  r.advance(2 * kMin);
  TEST_ASSERT_TRUE(r.n(W::StartSta) > starts);
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));

  r.connect_ok();
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_FALSE(r.net.ap_escalated());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApDown));
  TEST_ASSERT_EQUAL(W::StopAp, r.wifi.log.back().kind);
}

void test_escalation_counts_from_last_link_loss_not_from_boot() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(250 * kSec);
  r.connect_ok();
  r.advance(10 * kSec);
  r.net.on_sta_disconnected(NetDownReason::LinkLost);
  const uint64_t lost_at = r.now();
  r.advance(5 * kMin - 1);
  TEST_ASSERT_FALSE(r.net.ap_on());
  r.advance(1);
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT64(lost_at + 5 * kMin, r.wifi.last(W::StartAp)->at_us);
}

void test_wifi_down_for_a_day_never_stops_retrying_and_never_gives_up() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.run_failing(24 * 60 * kMin, NetDownReason::AuthFail);
  // 1+2+4+8+16 s of ramp, then one attempt every 30 s.
  TEST_ASSERT_TRUE(r.n(W::StartSta) >= 2880 && r.n(W::StartSta) <= 2890);
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::StaDown));  // AuthFail reported once
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApUp));
  TEST_ASSERT_EQUAL_UINT32(0, r.n(S::ApDown));
  TEST_ASSERT_EQUAL(State::ApSta, r.net.state());
  // Recovery after a day.
  r.connect_ok();
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApDown));
}

// ---------------------------------------------------- unusable admin record

// The admin record exists in flash but cannot be read (corrupt, newer
// schema): the device must not fall back to the open first-boot setup mode.
NetConfig faulty(const char* ssid = "", const char* psk = "") {
  NetConfig c{ssid, psk, false};
  c.auth_fault = true;
  return c;
}

void test_auth_fault_without_creds_keeps_setup_routes_closed() {
  Rig r;
  r.net.on_boot(faulty(), kMac);
  TEST_ASSERT_EQUAL(State::SetupAp, r.net.state());
  TEST_ASSERT_TRUE(r.net.ap_on());  // nothing else to talk to
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(0, r.net.setup_expires_at_us());
  TEST_ASSERT_FALSE(r.sink.last(S::SetupMode)->active);
  TEST_ASSERT_TRUE(r.net.auth_fault());
  r.advance(24 * 60 * kMin);
  TEST_ASSERT_FALSE(r.net.setup_active());
}

void test_auth_fault_with_creds_runs_sta_only() {
  Rig r;
  r.net.on_boot(faulty("home", "secret123"), kMac);
  TEST_ASSERT_EQUAL(State::StaConnecting, r.net.state());
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StartAp));
  r.connect_ok();
  TEST_ASSERT_FALSE(r.net.setup_active());
}

void test_auth_fault_setup_opens_only_through_the_button_and_expires() {
  Rig r;
  r.net.on_boot(faulty(), kMac);
  r.advance(1 * kMin);
  const uint64_t t0 = r.now();
  r.net.on_button_setup();
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.sink.last(S::SetupMode)->active);
  // A faulty record is a regular, bounded window, never the open-ended one.
  TEST_ASSERT_EQUAL_UINT64(t0 + 10 * kMin, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL_UINT64(t0 + 10 * kMin, r.sink.last(S::SetupMode)->expires_at_us);
  r.advance(10 * kMin);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
}

void test_auth_fault_blocks_scan_and_setup_saves_until_the_button() {
  Rig r;
  r.net.on_boot(faulty(), kMac);
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::NotInSetupMode,
                    r.net.request_scan());
  r.net.on_setup_saved({"evil", "password123", true});
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StartSta));
  r.net.on_button_setup();
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::Started, r.net.request_scan());
}

void test_auth_fault_repair_through_setup_clears_the_flag() {
  Rig r;
  r.net.on_boot(faulty(), kMac);
  r.net.on_button_setup();
  // POST /api/setup stored a new admin record and Wi-Fi credentials.
  r.net.on_setup_saved({"home", "secret123", true});
  TEST_ASSERT_FALSE(r.net.auth_fault());
  TEST_ASSERT_TRUE(r.net.setup_active());  // still inside its window
  r.connect_ok();
  r.advance(15 * kSec);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_FALSE(r.net.ap_on());
}

void test_auth_fault_appearing_later_closes_the_open_setup_mode() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);  // first boot: power-on window
  TEST_ASSERT_TRUE(r.net.setup_active());
  r.net.on_config_changed(faulty());
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_FALSE(r.sink.last(S::SetupMode)->active);
  r.net.on_config_changed(no_creds(false));  // record gone: no new window
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
}

void test_auth_fault_appearing_keeps_a_button_window() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.net.on_button_setup();
  r.net.on_config_changed(faulty());
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(10 * kMin, r.net.setup_expires_at_us());
}

// ----------------------------------------------------------- clock offsets

// The same scripted day, started at `start` microseconds. Offsets sit where
// 32 bit millisecond and signed 64 bit microsecond counters wrap.
std::string run_day(uint64_t start) {
  Rig r;
  r.clock.advance_us(start);
  r.net.on_boot(creds(), kMac);
  std::string trace;
  auto note = [&](const char* what) {
    trace += what;
    trace += ':';
    trace += std::to_string(static_cast<int>(r.net.state()));
    trace += r.net.setup_active() ? 's' : '-';
    trace += r.net.ap_on() ? 'a' : '-';
    trace += ' ';
  };
  r.run_failing(7 * kMin, NetDownReason::NoAp);
  note("failing");
  r.connect_ok();
  note("up");
  r.net.on_button_setup();
  note("button");
  r.advance(10 * kMin);
  note("window-over");
  r.net.on_sta_disconnected(NetDownReason::LinkLost);
  r.advance(6 * kMin);
  note("down");
  r.connect_ok();
  r.advance(1 * kMin);
  note("back");
  trace += "wifi=" + std::to_string(r.wifi.log.size());
  trace += " events=" + std::to_string(r.sink.log.size());
  return trace;
}

void test_timeline_is_identical_across_clock_boundaries() {
  const std::string base = run_day(0);
  const uint64_t ms32 = (1ull << 32) * 1000ull;  // 2^32 ms in us
  TEST_ASSERT_EQUAL_STRING(base.c_str(), run_day(ms32 - 2 * kMin).c_str());
  TEST_ASSERT_EQUAL_STRING(base.c_str(), run_day(ms32 - 12 * kMin).c_str());
  const uint64_t i63 = 1ull << 63;
  TEST_ASSERT_EQUAL_STRING(base.c_str(), run_day(i63 - 2 * kMin).c_str());
  TEST_ASSERT_EQUAL_STRING(base.c_str(), run_day(i63 - 20 * kMin).c_str());
}

// ---------------------------------------------------------------- button

void test_button_during_sta_up_opens_ap_for_ten_minutes() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  r.advance(30 * kSec);
  const uint64_t t0 = r.now();
  r.wifi.clear();
  r.sink.clear();

  r.net.on_button_setup();
  TEST_ASSERT_EQUAL(State::ApSta, r.net.state());
  TEST_ASSERT_TRUE(r.net.sta_up());  // STA untouched
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));
  TEST_ASSERT_EQUAL_UINT32(1, r.wifi.log.size());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApUp));
  TEST_ASSERT_TRUE(r.sink.last(S::SetupMode)->active);
  TEST_ASSERT_EQUAL_UINT64(t0 + 10 * kMin, r.sink.last(S::SetupMode)->expires_at_us);
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(t0 + 10 * kMin, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL_UINT64(t0 + 10 * kMin, r.net.next_due_us());

  r.advance(10 * kMin - 1);
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(1);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StopAp));
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApDown));
  TEST_ASSERT_FALSE(r.sink.last(S::SetupMode)->active);
  TEST_ASSERT_EQUAL_UINT64(0, r.sink.last(S::SetupMode)->expires_at_us);
  TEST_ASSERT_EQUAL_UINT64(kNever, r.net.next_due_us());
}

void test_only_another_button_press_extends_the_window() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  r.net.on_button_setup();
  r.advance(9 * kMin);
  r.net.on_button_setup();
  TEST_ASSERT_EQUAL_UINT64(19 * kMin, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));  // AP not restarted
  r.advance(1 * kMin);                           // t = 10 min
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_TRUE(r.net.setup_active());
  r.advance(9 * kMin - 1);
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(1);
  TEST_ASSERT_FALSE(r.net.ap_on());
}

void test_button_while_connecting_keeps_sta_running() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(3 * kSec);
  r.net.on_button_setup();
  TEST_ASSERT_EQUAL(State::ApSta, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopSta));
  TEST_ASSERT_TRUE(r.net.connect_outstanding());
  r.connect_ok();
  // Window still open after STA_UP: it was not a setup save.
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL(State::ApSta, r.net.state());
  r.advance(10 * kMin);
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
}

void test_button_without_creds_opens_window_but_ap_stays_after_expiry() {
  Rig r;
  r.net.on_boot(no_creds(true), kMac);
  r.advance(1 * kMin);
  r.net.on_button_setup();
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartAp));  // already up: no restart
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.sink.last(S::SetupMode)->active);
  TEST_ASSERT_EQUAL_UINT64(11 * kMin, r.sink.last(S::SetupMode)->expires_at_us);
  r.advance(10 * kMin);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());  // nothing else to talk to
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopAp));
}

// ------------------------------------------------------- setup save flow

void test_first_setup_saved_connects_then_closes_ap_after_grace() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(60 * kSec);
  r.net.on_setup_saved(creds(true));

  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartSta));
  TEST_ASSERT_EQUAL_UINT64(60 * kSec, r.wifi.last(W::StartSta)->at_us);
  TEST_ASSERT_EQUAL(State::ApSta, r.net.state());
  TEST_ASSERT_TRUE(r.net.ap_on());
  // Still the power-on window: a save does not extend it.
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(10 * kMin, r.net.setup_expires_at_us());
  TEST_ASSERT_EQUAL_UINT64(10 * kMin, r.sink.last(S::SetupMode)->expires_at_us);

  r.advance(5 * kSec);
  r.net.on_sta_connected();
  r.net.on_got_ip(kIp, -50);
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::StaUp));
  TEST_ASSERT_TRUE(r.net.ap_on());  // still up so the UI can show the result
  TEST_ASSERT_EQUAL_UINT64(80 * kSec, r.net.setup_expires_at_us());
  r.advance(15 * kSec - 1);
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.advance(1);
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApDown));
  TEST_ASSERT_FALSE(r.sink.last(S::SetupMode)->active);
}

void test_wrong_password_keeps_setup_ap_then_recovers_with_new_creds() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(60 * kSec);
  r.net.on_setup_saved({"home", "wrongpass1", true});
  r.run_failing(5 * kMin, NetDownReason::AuthFail);
  TEST_ASSERT_EQUAL(NetDownReason::AuthFail, *r.net.last_down_reason());
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_TRUE(r.net.ap_escalated());

  // The power-on window ends, escalation keeps the AP.
  r.run_failing(6 * kMin, NetDownReason::AuthFail);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(S::ApDown));
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::ApUp));

  // Owner presses the button and fixes the password.
  r.net.on_button_setup();
  r.net.on_setup_saved({"home", "rightpass1", true});
  TEST_ASSERT_EQUAL_STRING("rightpass1", r.wifi.last(W::StartSta)->psk.c_str());
  TEST_ASSERT_EQUAL_UINT64(r.now(), r.wifi.last(W::StartSta)->at_us);
  r.net.on_got_ip(kIp, -48);
  TEST_ASSERT_TRUE(r.net.sta_up());
  r.advance(15 * kSec);
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
}

void test_setup_saved_is_ignored_outside_setup_mode() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  const size_t cmds = r.wifi.log.size();
  TEST_ASSERT_FALSE(r.net.on_setup_saved({"evil", "password123", true}));
  TEST_ASSERT_EQUAL_UINT32(cmds, r.wifi.log.size());
  TEST_ASSERT_TRUE(r.net.sta_up());
  // Window expired: ignored again.
  r.net.on_button_setup();
  r.advance(10 * kMin);
  r.net.on_setup_saved({"evil", "password123", true});
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopSta));
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartSta));
}

void test_setup_saved_with_same_creds_while_up_closes_ap_after_grace() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  r.net.on_button_setup();
  r.advance(1 * kMin);
  r.net.on_setup_saved(creds(true));  // e.g. only the device name changed
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StopSta));
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StartSta));
  r.advance(15 * kSec);
  TEST_ASSERT_FALSE(r.net.ap_on());
}

void test_button_after_setup_save_cancels_the_early_ap_close() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  r.net.on_button_setup();
  r.net.on_setup_saved({"other-net", "password456", true});
  r.advance(30 * kSec);
  r.net.on_button_setup();  // owner wants to keep the setup UI
  r.net.on_got_ip(kIp, -50);
  TEST_ASSERT_TRUE(r.net.sta_up());
  r.advance(1 * kMin);
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL_UINT64(30 * kSec + 10 * kMin, r.net.setup_expires_at_us());
}

void test_setup_saved_with_only_admin_password_keeps_ap_for_a_window() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  r.advance(10 * kSec);
  r.net.on_setup_saved(no_creds(true));
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_TRUE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(10 * kMin, r.net.setup_expires_at_us());
  r.advance(10 * kMin);
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_TRUE(r.net.ap_on());  // no STA creds: AP is the only way in
}

// --------------------------------------------------------- config change

void test_config_change_with_same_credentials_does_not_restart_sta() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  const size_t cmds = r.wifi.log.size();
  r.net.on_config_changed(creds());
  TEST_ASSERT_EQUAL_UINT32(cmds, r.wifi.log.size());
  TEST_ASSERT_TRUE(r.net.sta_up());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(S::StaDown));
}

void test_config_change_with_new_credentials_reconnects() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  r.advance(10 * kSec);
  r.net.on_config_changed({"other-net", "password456", true});
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StopSta));
  TEST_ASSERT_FALSE(r.net.sta_up());
  TEST_ASSERT_EQUAL(NetDownReason::Other, r.sink.last(S::StaDown)->reason);
  TEST_ASSERT_EQUAL_UINT32(2, r.n(W::StartSta));
  TEST_ASSERT_EQUAL_STRING("other-net", r.wifi.last(W::StartSta)->ssid.c_str());
  TEST_ASSERT_EQUAL_UINT64(r.now(), r.wifi.last(W::StartSta)->at_us);
  r.net.on_got_ip(kIp + 5, -60);
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
}

void test_config_change_cancels_attempt_in_flight() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(2 * kSec);
  TEST_ASSERT_TRUE(r.net.connect_outstanding());
  r.net.on_config_changed({"other-net", "password456", true});
  // Start, Stop, Start.
  TEST_ASSERT_EQUAL(W::StopSta, r.wifi.log[1].kind);
  TEST_ASSERT_EQUAL(W::StartSta, r.wifi.log[2].kind);
}

void test_removing_credentials_stops_sta_and_opens_ap() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  r.net.on_config_changed(no_creds(true));
  TEST_ASSERT_EQUAL_UINT32(1, r.n(W::StopSta));
  TEST_ASSERT_EQUAL(State::SetupAp, r.net.state());
  TEST_ASSERT_FALSE(r.net.setup_active());
  TEST_ASSERT_EQUAL_UINT64(kNever, r.net.next_due_us());
  // A late disconnect event of the stopped link is ignored.
  r.net.on_sta_disconnected(NetDownReason::LinkLost);
  TEST_ASSERT_EQUAL_UINT32(1, r.n(S::StaDown));
}

void test_losing_the_admin_record_raises_the_ap_but_opens_no_window() {
  Rig r;
  r.net.on_boot(creds(true), kMac);
  r.connect_ok();
  r.net.on_config_changed(creds(false));
  TEST_ASSERT_FALSE(r.net.setup_active());  // only power-on or the button
  TEST_ASSERT_TRUE(r.net.ap_on());
  r.net.on_config_changed(creds(true));
  TEST_ASSERT_FALSE(r.net.ap_on());
  TEST_ASSERT_EQUAL(State::StaUp, r.net.state());
}

// ------------------------------------------------------------------ scan

void test_scan_only_in_setup_mode_and_rate_limited() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.connect_ok();
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::NotInSetupMode, r.net.request_scan());
  TEST_ASSERT_EQUAL_UINT32(0, r.n(W::StartScan));

  r.net.on_button_setup();
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::Started, r.net.request_scan());
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::RateLimited, r.net.request_scan());
  r.advance(5 * kSec - 1);
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::RateLimited, r.net.request_scan());
  r.advance(1);
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::Started, r.net.request_scan());
  TEST_ASSERT_EQUAL_UINT32(2, r.n(W::StartScan));

  r.advance(10 * kMin);  // window over
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::NotInSetupMode, r.net.request_scan());
}

void test_scan_not_allowed_on_escalation_ap_alone() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  r.advance(5 * kMin);
  TEST_ASSERT_TRUE(r.net.ap_on());
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::NotInSetupMode, r.net.request_scan());
}

void test_scan_allowed_in_first_boot_setup() {
  Rig r;
  r.net.on_boot(no_creds(false), kMac);
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::Started, r.net.request_scan());
  r.advance(10 * kMin);
  TEST_ASSERT_EQUAL(NetStateMachine::ScanStart::NotInSetupMode,
                    r.net.request_scan());
}

// ------------------------------------------------------------ next_due_us

void test_next_due_tracks_the_earliest_deadline() {
  Rig r;
  r.net.on_boot(creds(), kMac);
  TEST_ASSERT_EQUAL_UINT64(20 * kSec, r.net.next_due_us());  // connect timeout
  r.net.on_sta_disconnected(NetDownReason::NoAp);
  TEST_ASSERT_EQUAL_UINT64(1 * kSec, r.net.next_due_us());   // retry
  r.net.on_button_setup();
  TEST_ASSERT_EQUAL_UINT64(1 * kSec, r.net.next_due_us());   // still the retry
  r.advance(1 * kSec);
  TEST_ASSERT_EQUAL_UINT64(21 * kSec, r.net.next_due_us());
  r.advance(21 * kSec);
  TEST_ASSERT_TRUE(r.net.next_due_us() > r.now());
}

}  // namespace

void run_state_tests() {
  RUN_TEST(test_boot_without_creds_and_admin_opens_setup_ap_only);
  RUN_TEST(test_first_boot_window_closes_at_exactly_ten_minutes);
  RUN_TEST(test_late_tick_after_the_window_still_reads_as_closed);
  RUN_TEST(test_closed_first_boot_window_refuses_scan_and_setup_saves);
  RUN_TEST(test_button_reopens_an_expired_first_boot_window);
  RUN_TEST(test_button_during_the_first_boot_window_extends_it);
  RUN_TEST(test_reboot_rearms_the_first_boot_window);
  RUN_TEST(test_unclaimed_with_creds_keeps_the_ap_after_the_window);
  RUN_TEST(test_unclaimed_escalation_ap_outlives_window_and_recovery);
  RUN_TEST(test_first_boot_window_across_clock_boundaries);
  RUN_TEST(test_setup_save_does_not_extend_the_first_boot_window);
  RUN_TEST(test_boot_without_creds_but_with_admin_keeps_ap_without_setup_mode);
  RUN_TEST(test_boot_with_creds_starts_sta_only);
  RUN_TEST(test_boot_with_creds_but_no_admin_runs_apsta_in_setup_mode);
  RUN_TEST(test_invalid_credentials_count_as_missing);
  RUN_TEST(test_inputs_before_boot_and_second_boot_are_ignored);
  RUN_TEST(test_connect_success_reaches_sta_up_once);
  RUN_TEST(test_auth_failure_is_reported_distinctly_from_no_ap);
  RUN_TEST(test_backoff_sequence_1_2_4_8_16_30_30_30_30);
  RUN_TEST(test_backoff_jitter_applies_to_retry_delay);
  RUN_TEST(test_connect_timeout_cancels_attempt_before_retrying);
  RUN_TEST(test_connect_timeout_after_association_means_no_ip);
  RUN_TEST(test_link_loss_reconnects_immediately_and_backoff_restarts);
  RUN_TEST(test_link_loss_keeps_reported_reason_from_driver);
  RUN_TEST(test_repeated_link_losses_always_reconnect_immediately);
  RUN_TEST(test_stale_and_duplicate_events_are_ignored);
  RUN_TEST(test_five_minutes_of_failing_sta_open_the_ap_but_not_setup_mode);
  RUN_TEST(test_escalation_counts_from_last_link_loss_not_from_boot);
  RUN_TEST(test_wifi_down_for_a_day_never_stops_retrying_and_never_gives_up);
  RUN_TEST(test_button_during_sta_up_opens_ap_for_ten_minutes);
  RUN_TEST(test_only_another_button_press_extends_the_window);
  RUN_TEST(test_button_while_connecting_keeps_sta_running);
  RUN_TEST(test_button_without_creds_opens_window_but_ap_stays_after_expiry);
  RUN_TEST(test_first_setup_saved_connects_then_closes_ap_after_grace);
  RUN_TEST(test_wrong_password_keeps_setup_ap_then_recovers_with_new_creds);
  RUN_TEST(test_setup_saved_is_ignored_outside_setup_mode);
  RUN_TEST(test_setup_saved_with_same_creds_while_up_closes_ap_after_grace);
  RUN_TEST(test_button_after_setup_save_cancels_the_early_ap_close);
  RUN_TEST(test_setup_saved_with_only_admin_password_keeps_ap_for_a_window);
  RUN_TEST(test_config_change_with_same_credentials_does_not_restart_sta);
  RUN_TEST(test_config_change_with_new_credentials_reconnects);
  RUN_TEST(test_config_change_cancels_attempt_in_flight);
  RUN_TEST(test_removing_credentials_stops_sta_and_opens_ap);
  RUN_TEST(test_losing_the_admin_record_raises_the_ap_but_opens_no_window);
  RUN_TEST(test_scan_only_in_setup_mode_and_rate_limited);
  RUN_TEST(test_scan_not_allowed_on_escalation_ap_alone);
  RUN_TEST(test_scan_allowed_in_first_boot_setup);
  RUN_TEST(test_auth_fault_without_creds_keeps_setup_routes_closed);
  RUN_TEST(test_auth_fault_with_creds_runs_sta_only);
  RUN_TEST(test_auth_fault_setup_opens_only_through_the_button_and_expires);
  RUN_TEST(test_auth_fault_blocks_scan_and_setup_saves_until_the_button);
  RUN_TEST(test_auth_fault_repair_through_setup_clears_the_flag);
  RUN_TEST(test_auth_fault_appearing_later_closes_the_open_setup_mode);
  RUN_TEST(test_auth_fault_appearing_keeps_a_button_window);
  RUN_TEST(test_timeline_is_identical_across_clock_boundaries);
  RUN_TEST(test_next_due_tracks_the_earliest_deadline);
  RUN_TEST(test_late_save_keeps_the_ap_but_not_setup_mode_until_up_plus_grace);
  RUN_TEST(test_late_save_with_a_wrong_password_drops_the_ap_when_it_fails);
  RUN_TEST(test_late_save_that_times_out_drops_the_ap_after_the_attempt);
  RUN_TEST(test_failed_save_inside_the_window_holds_nothing_afterwards);
  RUN_TEST(test_save_that_connects_just_before_the_end_still_gets_the_grace);
  RUN_TEST(test_late_save_of_the_current_credentials_still_gets_the_grace);
  RUN_TEST(test_late_save_hold_follows_a_newer_config);
  RUN_TEST(test_button_during_a_held_ap_opens_a_normal_window);
}
