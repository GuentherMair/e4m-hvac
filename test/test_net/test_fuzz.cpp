#include <unity.h>

#include <cstdint>
#include <string>
#include <vector>

#include "e4m/net/net_state.hpp"
#include "e4m/ports.hpp"
#include "e4m/types.hpp"
#include "fake_clock.hpp"
#include "net_fake_random.hpp"
#include "net_fake_sink.hpp"
#include "net_fake_wifi.hpp"
#include "net_rig.hpp"
#include "suites.hpp"

using namespace nettest;
using e4m::fakes::NetXorShift;

namespace {

// Random event sequences against an independent model of what the machine
// must never do. The model is built only from observed commands and events.
class FuzzRun {
 public:
  explicit FuzzRun(uint32_t seed)
      : prng_(seed * 2654435761u + 1), jitter_(seed ^ 0xA5A5A5A5u),
        net_(clock_, wifi_, sink_, jitter_) {
    wifi_.clock = &clock_;
    sink_.clock = &clock_;
  }

  void run(int steps) {
    const int boot_step = static_cast<int>(prng_.below(4));
    for (int i = 0; i < steps; ++i) {
      if (i == boot_step) {
        const NetConfig cfg = random_cfg();
        net_.on_boot(cfg, kMac);
        apply_model(cfg);
        booted_ = true;
        boot_at_ = clock_.now_us();
        if (!cfg.admin_password_set) open_model_window();
      } else {
        step();
      }
      ++ops_;
      check();
    }
  }

 private:
  NetConfig random_cfg() {
    static const char* const kSsid[] = {"", "home", "alt-net", "home", "x"};
    static const char* const kPsk[] = {"", "secret123", "password456",
                                       "short", "secret123"};
    const uint32_t i = prng_.below(5);
    return {kSsid[i], kPsk[i], prng_.below(4) != 0};
  }

  void apply_model(const NetConfig& cfg) {
    model_admin_ = cfg.admin_password_set;
    model_creds_ = is_valid_sta_ssid(cfg.ssid) && is_valid_sta_psk(cfg.psk);
  }

  void open_model_window() {
    window_opened_ = true;
    window_at_ = clock_.now_us();
  }

  void advance(uint64_t us) {
    const uint64_t target = clock_.now_us() + us;
    for (int guard = 0;; ++guard) {
      TEST_ASSERT_TRUE_MESSAGE(guard < 100000, "tick loop does not progress");
      const uint64_t due = net_.next_due_us();
      if (due > target) break;
      if (due > clock_.now_us()) clock_.advance_us(due - clock_.now_us());
      net_.tick();
      check();
    }
    if (target > clock_.now_us()) clock_.advance_us(target - clock_.now_us());
    net_.tick();
  }

  void step() {
    static const uint64_t kJumps[] = {0,          1,           1000,
                                      200000,     1 * kSec,    5 * kSec,
                                      19 * kSec,  21 * kSec,   31 * kSec,
                                      301 * kSec, 11 * kMin};
    switch (prng_.below(12)) {
      case 0: case 1: case 2:
        advance(kJumps[prng_.below(sizeof(kJumps) / sizeof(kJumps[0]))]);
        break;
      case 3:
        net_.on_sta_connected();
        break;
      case 4: case 5: {
        net_.on_got_ip(prng_.below(2) ? kIp : kIp + 1,
                       static_cast<int8_t>(prng_.below(100)) - 100);
        inflight_ = false;
        break;
      }
      case 6: case 7: {
        static const NetDownReason kReasons[] = {
            NetDownReason::LinkLost, NetDownReason::AuthFail,
            NetDownReason::NoAp, NetDownReason::Other};
        net_.on_sta_disconnected(kReasons[prng_.below(4)]);
        inflight_ = false;
        break;
      }
      case 8:
        net_.on_button_setup();
        if (booted_) open_model_window();
        break;
      case 9: {
        // Documented contract: a setup save counts only in setup mode.
        const bool was_active = net_.setup_active();
        const NetConfig cfg = random_cfg();
        net_.on_setup_saved(cfg);
        if (was_active) {
          apply_model(cfg);
          saved_ = true;
          save_at_ = clock_.now_us();
        }
        break;
      }
      case 10: {
        const NetConfig cfg = random_cfg();
        net_.on_config_changed(cfg);
        apply_model(cfg);
        save_at_ = clock_.now_us();  // new credentials restart the attempt
        break;
      }
      default:
        net_.request_scan();
        break;
    }
  }

  void consume_new_outputs() {
    for (; wifi_seen_ < wifi_.log.size(); ++wifi_seen_) {
      const auto& c = wifi_.log[wifi_seen_];
      switch (c.kind) {
        case W::StartSta:
          // Never a second connect while one is unresolved.
          TEST_ASSERT_FALSE_MESSAGE(inflight_, "two outstanding connects");
          inflight_ = true;
          TEST_ASSERT_TRUE(is_valid_sta_ssid(c.ssid));
          TEST_ASSERT_TRUE(is_valid_sta_psk(c.psk));
          ++starts_;
          break;
        case W::StopSta:
          inflight_ = false;
          break;
        case W::StartAp:
          TEST_ASSERT_FALSE_MESSAGE(ap_model_, "AP started twice");
          ap_model_ = true;
          TEST_ASSERT_EQUAL_STRING("HVAC-ABCDEF", c.ssid.c_str());
          break;
        case W::StopAp:
          TEST_ASSERT_TRUE_MESSAGE(ap_model_, "AP stopped while down");
          ap_model_ = false;
          break;
        case W::StartScan:
          break;
      }
    }
    for (; sink_seen_ < sink_.log.size(); ++sink_seen_) {
      const auto& e = sink_.log[sink_seen_];
      switch (e.kind) {
        case S::ApUp:
          TEST_ASSERT_FALSE_MESSAGE(ap_event_, "ApUp twice");
          ap_event_ = true;
          break;
        case S::ApDown:
          TEST_ASSERT_TRUE_MESSAGE(ap_event_, "ApDown without ApUp");
          ap_event_ = false;
          break;
        case S::StaUp:
          last_up_at_ = e.at_us;
          up_event_ = true;
          break;
        case S::StaDown:
          up_event_ = false;
          break;
        case S::SetupMode:
          sm_seen_ = true;
          sm_active_ = e.active;
          sm_expiry_ = e.expires_at_us;
          if (!e.active) TEST_ASSERT_EQUAL_UINT64(0, e.expires_at_us);
          break;
      }
    }
  }

  void check() {
    consume_new_outputs();
    const uint64_t now = clock_.now_us();
    const auto state = net_.state();

    if (!booted_) {
      TEST_ASSERT_EQUAL(NetStateMachine::State::Boot, state);
      TEST_ASSERT_EQUAL_UINT32(0, wifi_.log.size());
      return;
    }
    // Model and machine agree on the AP and on the in-flight connect.
    TEST_ASSERT_EQUAL(ap_model_, net_.ap_on());
    TEST_ASSERT_EQUAL(ap_model_, wifi_.ap_running);
    TEST_ASSERT_EQUAL(ap_model_, ap_event_);
    TEST_ASSERT_EQUAL(inflight_, net_.connect_outstanding());
    TEST_ASSERT_EQUAL(up_event_, net_.sta_up());
    if (net_.sta_up()) TEST_ASSERT_FALSE(inflight_);

    // Credentials and the missing-password rule follow the model.
    TEST_ASSERT_EQUAL(model_creds_, net_.has_sta_creds());
    // Only power-on of an unclaimed device or the button opens setup mode,
    // for 10 min at most; nothing else extends it.
    if (net_.setup_active()) {
      TEST_ASSERT_TRUE(window_opened_ && now - window_at_ < kSetupWindowUs);
      TEST_ASSERT_TRUE(net_.setup_expires_at_us() > now);
      TEST_ASSERT_TRUE(net_.setup_expires_at_us() <=
                       window_at_ + kSetupWindowUs);
    } else {
      TEST_ASSERT_EQUAL_UINT64(0, net_.setup_expires_at_us());
    }
    // The AP never runs without a reason, and always while unclaimed. A save
    // may hold it briefly: backoff, one attempt and the grace at most, counted
    // again from a later config change.
    const bool reason = net_.setup_active() || !model_admin_ ||
                        !net_.has_sta_creds() || net_.ap_escalated();
    if (reason) TEST_ASSERT_TRUE(ap_model_);
    if (!reason && ap_model_) {
      TEST_ASSERT_TRUE_MESSAGE(saved_, "held without a save");
      TEST_ASSERT_TRUE_MESSAGE(now - save_at_ < 36 * kSec + kConnectTimeoutUs +
                                                    kSetupDoneGraceUs,
                               "held too long");
    }
    if (net_.ap_escalated()) {
      TEST_ASSERT_TRUE(net_.has_sta_creds());
      TEST_ASSERT_FALSE(net_.sta_up());
      // Down for at least 5 min counted from boot or the last STA_UP.
      const uint64_t since = last_up_at_ > boot_at_ ? last_up_at_ : boot_at_;
      TEST_ASSERT_TRUE(now - since >= kApEscalationUs);
    }
    // Setup mode report matches the live view and its bound.
    TEST_ASSERT_TRUE(sm_seen_);
    TEST_ASSERT_EQUAL(net_.setup_active(), sm_active_);
    TEST_ASSERT_EQUAL_UINT64(net_.setup_expires_at_us(), sm_expiry_);
    if (sm_expiry_ != 0) {
      TEST_ASSERT_TRUE(sm_expiry_ > now);
      TEST_ASSERT_TRUE(sm_expiry_ <= now + kSetupWindowUs);
    }
    // State is consistent with the radios.
    switch (state) {
      case NetStateMachine::State::StaUp:
        TEST_ASSERT_TRUE(net_.sta_up());
        TEST_ASSERT_FALSE(ap_model_);
        break;
      case NetStateMachine::State::StaConnecting:
        TEST_ASSERT_FALSE(net_.sta_up());
        TEST_ASSERT_FALSE(ap_model_);
        TEST_ASSERT_TRUE(net_.has_sta_creds());
        break;
      case NetStateMachine::State::SetupAp:
        TEST_ASSERT_TRUE(ap_model_);
        TEST_ASSERT_FALSE(net_.has_sta_creds());
        TEST_ASSERT_FALSE(net_.sta_up());
        break;
      case NetStateMachine::State::ApSta:
        TEST_ASSERT_TRUE(ap_model_);
        TEST_ASSERT_TRUE(net_.has_sta_creds());
        break;
      case NetStateMachine::State::Boot:
        TEST_FAIL_MESSAGE("Boot after on_boot");
    }
    // Retries are paced: no connect storm.
    TEST_ASSERT_TRUE(starts_ <= 8 + now / 800000 + static_cast<uint64_t>(ops_));
    // Progress: nothing is due in the past after a tick.
    net_.tick();
    consume_new_outputs();
    TEST_ASSERT_TRUE(net_.next_due_us() > now);
  }

  e4m::fakes::FakeClock clock_;
  e4m::fakes::NetFakeWifi wifi_;
  e4m::fakes::NetFakeSink sink_;
  NetXorShift prng_;
  NetXorShift jitter_;
  NetStateMachine net_;

  bool booted_ = false;
  bool model_admin_ = false;
  bool model_creds_ = false;
  bool window_opened_ = false;
  uint64_t window_at_ = 0;
  bool saved_ = false;
  uint64_t save_at_ = 0;
  uint64_t boot_at_ = 0;
  uint64_t last_up_at_ = 0;
  uint64_t starts_ = 0;
  int ops_ = 0;
  size_t wifi_seen_ = 0, sink_seen_ = 0;
  bool inflight_ = false, ap_model_ = false, ap_event_ = false;
  bool up_event_ = false;
  bool sm_seen_ = false, sm_active_ = false;
  uint64_t sm_expiry_ = 0;
};

void test_1000_random_sequences_keep_all_invariants() {
  for (uint32_t seed = 1; seed <= 1000; ++seed) {
    FuzzRun run(seed);
    run.run(200);
  }
}

void test_random_sequences_with_long_idle_gaps() {
  // Huge clock jumps between events must not wedge or storm the machine.
  for (uint32_t seed = 5000; seed < 5050; ++seed) {
    e4m::fakes::FakeClock clock;
    e4m::fakes::NetFakeWifi wifi;
    e4m::fakes::NetFakeSink sink;
    NetXorShift prng(seed), jitter(seed + 1);
    NetStateMachine net(clock, wifi, sink, jitter);
    net.on_boot(creds(true), kMac);
    for (int i = 0; i < 100; ++i) {
      clock.advance_us(static_cast<uint64_t>(prng.below(48)) * 3600 * kSec +
                       prng.below(1000000));
      net.tick();
      if (prng.below(3) == 0 && net.connect_outstanding())
        net.on_got_ip(kIp, -50);
      if (prng.below(3) == 0) net.on_sta_disconnected(NetDownReason::LinkLost);
      // One tick per input at most: a late tick makes progress each call.
      for (int k = 0; k < 8 && net.next_due_us() <= clock.now_us(); ++k)
        net.tick();
      TEST_ASSERT_TRUE(net.next_due_us() > clock.now_us());
    }
  }
}

}  // namespace

void run_fuzz_tests() {
  RUN_TEST(test_1000_random_sequences_keep_all_invariants);
  RUN_TEST(test_random_sequences_with_long_idle_gaps);
}
