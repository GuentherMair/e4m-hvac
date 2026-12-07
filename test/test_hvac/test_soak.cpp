#include <unity.h>

#include <cmath>
#include <cstdio>

#include "e4m/cn105/frame.hpp"
#include "e4m/hvac/hvac.hpp"
#include "e4m/ports.hpp"
#include "e4m/units/convert.hpp"
#include "hvac_rig.hpp"
#include "suites.hpp"

using namespace hvactest;

namespace {

// Fixed-seed xorshift: identical on every host, unlike <random> adaptors.
struct Prng {
  uint64_t s;
  explicit Prng(uint64_t seed) : s(seed ? seed : 1) {}
  uint64_t next() {
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return s * 0x2545F4914F6CDD1Dull;
  }
  uint32_t below(uint32_t n) { return static_cast<uint32_t>(next() >> 33) % n; }
  bool chance(uint32_t percent) { return below(100) < percent; }
  uint64_t between(uint64_t lo, uint64_t hi) {
    return lo + below(static_cast<uint32_t>(hi - lo + 1));
  }
};

SettingsPatch random_patch(Prng& g) {
  SettingsPatch p;
  if (g.chance(40)) p.power = g.chance(50) ? Power::On : Power::Off;
  if (g.chance(30)) {
    p.mode = g.chance(6) ? static_cast<Mode>(9)
                         : static_cast<Mode>(g.below(5));
  }
  if (g.chance(40)) {
    const uint32_t k = g.below(100);
    if (k < 3) {
      p.setpoint_c = kNaN;
    } else {
      p.setpoint_c = 14.0f + static_cast<float>(g.below(40)) / 2.0f;
    }
  }
  if (g.chance(30)) {
    p.fan = g.chance(5) ? static_cast<Fan>(8) : static_cast<Fan>(g.below(6));
  }
  if (g.chance(25)) p.vane = static_cast<Vane>(g.below(7));
  if (g.chance(25)) p.wide_vane = static_cast<WideVane>(g.below(7));
  return p;
}

struct Soak {
  Rig r;
  Prng g;
  uint32_t next_id = 1;
  std::vector<uint32_t> submitted;
  uint64_t power_on_at = 0;
  uint64_t unmute_at = 0;
  uint64_t unignore_at = 0;
  size_t last_link_events = 0;

  explicit Soak(uint64_t seed) : g(seed) { r.unit.seed(seed); }

  void check() {
    for (const auto& v : r.violations) TEST_MESSAGE(v.c_str());
    TEST_ASSERT_EQUAL_UINT32(0, r.violations.size());
    TEST_ASSERT_TRUE_MESSAGE(r.sink.results.size() <= submitted.size(),
                             "more results than commands");
    // The link events strictly alternate, starting with up.
    for (size_t i = last_link_events; i < r.sink.links.size(); ++i) {
      TEST_ASSERT_EQUAL(i % 2 == 0, r.sink.links[i].up);
    }
    last_link_events = r.sink.links.size();
    TEST_ASSERT_TRUE_MESSAGE(r.hvac.snapshot().pending_cmds <= 16,
                             "pending commands out of bounds");
  }

  void submit_random() {
    const uint32_t id = next_id++;
    submitted.push_back(id);
    r.submit(id, random_patch(g));
  }

  void act() {
    HvacFakeUnit& u = r.unit;
    const uint32_t k = g.below(100);
    if (k < 28) {
      submit_random();
    } else if (k < 36) {
      if (g.chance(20)) {
        r.remote_clear();
      } else {
        const float v = 5.0f + static_cast<float>(g.below(90)) / 2.0f;
        r.remote(g.chance(5) ? kNaN : v);
      }
    } else if (k < 46) {
      u.user_change(random_patch(g));
    } else if (k < 52) {
      if (arm_faults()) u.drop_replies = 1 + static_cast<int>(g.below(4));
    } else if (k < 56) {
      if (arm_faults()) u.corrupt_replies = 1 + static_cast<int>(g.below(3));
    } else if (k < 60) {
      if (arm_faults()) u.truncate_replies = 1 + static_cast<int>(g.below(2));
    } else if (k < 64) {
      if (arm_faults()) u.garbage_bytes = 1 + static_cast<int>(g.below(40));
    } else if (k < 70) {
      if (arm_faults()) {
        u.delay_replies = 1 + static_cast<int>(g.below(4));
        u.extra_delay_us = g.between(400, 2500) * kMs;
      }
    } else if (k < 75) {
      if (arm_faults()) u.drop_acks = 1 + static_cast<int>(g.below(3));
    } else if (k < 78) {
      if (u.online) {
        u.power_off();
        power_on_at = r.now() + g.between(1, 70) * kSec;
      }
    } else if (k < 80) {
      u.mute = true;
      unmute_at = r.now() + g.between(1, 15) * kSec;
    } else if (k < 82) {
      u.ignore_mask = static_cast<uint8_t>(g.below(64));
      unignore_at = r.now() + g.between(2, 30) * kSec;
    } else if (k < 83) {
      u.ext = true;
    } else if (k < 85) {
      u.wide_vane_adj = !u.wide_vane_adj;
    } else if (k < 87) {
      Limits l;
      l.min_c = static_cast<uint8_t>(16 + g.below(5));
      l.max_c = static_cast<uint8_t>(26 + g.below(6));
      l.step = g.chance(50) ? 0.5f : 1.0f;
      l.heat_supported = g.chance(70);
      r.hvac.set_limits(l);
    } else if (k < 89) {
      r.hvac.set_debug_packets(g.chance(50));
      r.sink.packets.clear();
    } else if (k < 91) {
      u.trickle = !u.trickle;
    } else if (k < 93) {
      u.has_wide_vane = g.chance(80);
    } else if (k < 95) {
      const uint8_t junk[16] = {0x7F, 1, 2, 3};
      u.inject_to_host(r.now(),
                       e4m::fakes::cn105_reply::info_reply(0x7F, junk));
    } else if (k < 97) {
      r.hvac.set_remote_timeout_s(static_cast<uint32_t>(g.between(10, 400)));
    } else {
      submit_random();
      submit_random();
      submit_random();
    }
  }

  uint64_t faults_until = 0;

  bool arm_faults() {
    if (r.now() < faults_until) return false;  // one fault window at a time
    faults_until = r.now() + g.between(5, 40) * kSec;
    return true;
  }

  void housekeeping() {
    HvacFakeUnit& u = r.unit;
    if (faults_until && r.now() >= faults_until) {
      faults_until = 0;
      u.drop_replies = u.drop_acks = u.corrupt_replies = 0;
      u.truncate_replies = u.delay_replies = u.garbage_bytes = 0;
    }
    if (!u.online && power_on_at && r.now() >= power_on_at) {
      if (g.chance(10)) u.baud = (u.baud == 2400) ? 9600 : 2400;
      u.power_on();
      power_on_at = 0;
    }
    if (u.mute && r.now() >= unmute_at) u.mute = false;
    if (u.ignore_mask && r.now() >= unignore_at) u.ignore_mask = 0;
    // Bound the logs: the gap checks are done online by the rig.
    if (r.uart.tx_log.size() > 20000) r.uart.tx_log.clear();
    if (r.unit.host_frames.size() > 20000) r.unit.host_frames.clear();
    if (r.sink.status_log.size() > 20000) r.sink.status_log.clear();
  }

  void run(uint64_t seconds) {
    const uint64_t end = r.now() + seconds * kSec;
    r.hvac.start(r.now());
    // Faults begin once the first connect had a chance to complete.
    r.run_for(20 * kSec);
    uint64_t next_act = r.now();
    while (r.now() < end) {
      const uint64_t target = std::min(end, next_act);
      r.run_to(target);
      housekeeping();
      if (r.now() >= next_act) {
        act();
        next_act = r.now() + g.between(200, 25000) * kMs;
        check();
      }
    }
  }

  void drain_and_verify() {
    HvacFakeUnit& u = r.unit;
    u.mute = false;
    u.drop_replies = u.drop_acks = u.corrupt_replies = u.truncate_replies = 0;
    u.delay_replies = u.garbage_bytes = 0;
    u.ignore_mask = 0;
    u.apply_sets = true;
    u.has_wide_vane = true;
    if (!u.online) u.power_on();
    r.hvac.set_limits(Limits{});
    r.hvac.set_remote_timeout_s(120);
    r.run_for(900 * kSec);
    TEST_ASSERT_TRUE_MESSAGE(r.hvac.connected(), "not reconnected");

    // A healthy unit takes a final command.
    const uint32_t id = next_id++;
    submitted.push_back(id);
    SettingsPatch p;
    p.power = Power::On;
    p.mode = Mode::Cool;
    p.setpoint_c = 24.0f;
    r.submit(id, p);
    r.run_for(240 * kSec);

    for (uint32_t i : submitted) {
      TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, r.sink.results_for(i),
                                       "not exactly one result per id");
    }
    TEST_ASSERT_EQUAL_UINT32(submitted.size(), r.sink.results.size());
    for (const auto& e : r.sink.results) {
      const int why = static_cast<int>(e.r.reason);
      switch (e.r.result) {
        case CmdResult::Applied:
          TEST_ASSERT_EQUAL_INT(static_cast<int>(CmdReason::None), why);
          break;
        case CmdResult::Rejected:
          TEST_ASSERT_TRUE(e.r.reason == CmdReason::Range ||
                           e.r.reason == CmdReason::Unsupported ||
                           e.r.reason == CmdReason::Invalid);
          break;
        case CmdResult::Failed:
          TEST_ASSERT_TRUE(e.r.reason == CmdReason::Link ||
                           e.r.reason == CmdReason::Timeout ||
                           e.r.reason == CmdReason::Mismatch);
          break;
      }
    }
    TEST_ASSERT_EQUAL(static_cast<int>(CmdResult::Applied),
                      static_cast<int>(r.sink.result_of(id)->r.result));

    // The reported state is the unit's state, and the remote temperature
    // is fed exactly while it is active.
    const hvac::Snapshot s = r.hvac.snapshot();
    TEST_ASSERT_TRUE_MESSAGE(s.link, "s.link");
    TEST_ASSERT_TRUE_MESSAGE(s.settings.power == u.s.power, "reported != unit");
    TEST_ASSERT_TRUE_MESSAGE(s.settings.mode == u.s.mode, "reported != unit");
    TEST_ASSERT_TRUE_MESSAGE(s.settings.fan == u.s.fan, "reported != unit");
    TEST_ASSERT_TRUE_MESSAGE(s.settings.vane == u.s.vane, "reported != unit");
    TEST_ASSERT_TRUE_MESSAGE(s.settings.wide_vane == u.s.wide_vane,
                             "reported != unit");
    TEST_ASSERT_EQUAL_FLOAT(u.s.setpoint_c, s.settings.setpoint_c);
    TEST_ASSERT_EQUAL(s.status.remote_active, u.remote_c.has_value());
    TEST_ASSERT_EQUAL_UINT8(0, s.pending_cmds);
    check();
  }
};

void soak_for(uint64_t seed, uint64_t seconds) {
  Soak s(seed);
  s.run(seconds);
  s.drain_and_verify();
  // Fault injection must have exercised the failure paths.
  const hvac::Counters c = s.r.hvac.counters();
  char msg[64];
  snprintf(msg, sizeof msg, "seed %llu timeouts=%u losses=%u",
           static_cast<unsigned long long>(seed), c.reply_timeouts,
           c.link_losses);
  TEST_ASSERT_TRUE_MESSAGE(c.reply_timeouts > 0, msg);
  TEST_ASSERT_TRUE_MESSAGE(c.link_losses > 0, msg);
}

}  // namespace

void test_soak_fixed_seed_200000_seconds() {
  Soak s(0xC0FFEE);
  s.run(200000);
  s.drain_and_verify();
  const hvac::Counters c = s.r.hvac.counters();
  size_t applied = 0, rejected = 0, failed = 0;
  for (const auto& e : s.r.sink.results) {
    applied += e.r.result == CmdResult::Applied;
    rejected += e.r.result == CmdResult::Rejected;
    failed += e.r.result == CmdResult::Failed;
  }
  char msg[200];
  snprintf(msg, sizeof msg,
           "t=%llus tx=%u rx=%u timeouts=%u losses=%u cmds=%zu applied=%zu "
           "rejected=%zu failed=%zu",
           static_cast<unsigned long long>(s.r.now() / kSec), c.packets_tx,
           c.frames_rx, c.reply_timeouts, c.link_losses, s.submitted.size(),
           applied, rejected, failed);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE_MESSAGE(c.link_losses > 50, msg);
  TEST_ASSERT_TRUE_MESSAGE(applied > 1000 && rejected > 100, msg);
  TEST_ASSERT_TRUE_MESSAGE(failed > 100, msg);
}

void test_soak_many_short_seeds() {
  for (uint64_t seed = 1; seed <= 12; ++seed) soak_for(seed * 7919, 6000);
}

void run_soak_tests() {
  RUN_TEST(test_soak_fixed_seed_200000_seconds);
  RUN_TEST(test_soak_many_short_seeds);
}
