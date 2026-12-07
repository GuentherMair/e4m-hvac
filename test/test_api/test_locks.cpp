#include <unity.h>

#include <cstddef>
#include <new>
#include <string>

#include "api_lock_probe.hpp"
#include "api_rig.hpp"
#include "api_suites.hpp"
#include "e4m/api/config_engine.hpp"

using namespace apitest;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

// A second Api over the rig's state whose crypto notes the lock state, as
// the glue holds the locks around every request.
struct Probe {
  explicit Probe(Rig& r)
      : rig(r),
        crypto(r.soft_crypto, locks),
        api(api::ApiDeps{r.clock, r.sessions, r.guard, crypto, r.random,
                         r.settings, r.setup, r.wifi, r.logs, r.debug,
                         r.system, r.state, r.commands, &r.ota, &r.log,
                         api::BuildInfo{"1.2.3", "en", kProject}, &locks}) {}

  Reply send(const Req& q) {
    api::Response resp;
    Reply out;
    out.out = api.handle(q.view(), resp);
    out.status = resp.status;
    out.body = std::string(resp.body());
    out.set_cookie = std::string(resp.set_cookie.view());
    return out;
  }

  Rig& rig;
  fakes::ApiFakeLocks locks;
  fakes::ApiLockProbeCrypto crypto;
  api::Api api;
};

bool stored_is(Rig& rig, const std::string& pw) {
  const settings::AuthRecord& rec = rig.settings.auth();
  if (rec.len == 0) return false;
  const auto parsed = auth::deserialize(rec.data.data(), rec.len);
  return parsed && auth::verify(*parsed, pw, rig.soft_crypto);
}

void balanced(const Probe& p) {
  TEST_ASSERT_TRUE(p.locks.held);
  TEST_ASSERT_EQUAL_UINT(p.locks.releases, p.locks.reacquires);
}

std::string login_body(const std::string& pw) {
  return "{\"password\":\"" + pw + "\"}";
}
std::string change_body(const std::string& cur, const std::string& nw) {
  return "{\"current\":\"" + cur + "\",\"new\":\"" + nw + "\"}";
}
std::string setup_body(const std::string& admin) {
  return "{\"ssid\":\"Home\",\"psk\":\"my-wifi-psk\",\"admin_password\":\"" +
         admin + "\"}";
}

// --- login -----------------------------------------------------------------

void test_login_derives_the_key_without_the_locks() {
  for (const char* pw : {kAdminPassword, "wrong password"}) {
    Rig rig;
    Probe p(rig);
    const Reply a = p.send(post("/api/login", login_body(pw)));
    TEST_ASSERT_EQUAL_UINT16(std::string(pw) == kAdminPassword ? 204 : 401,
                             a.status);
    TEST_ASSERT_EQUAL_UINT(1, p.crypto.held_at_pbkdf2.size());
    TEST_ASSERT_FALSE(p.crypto.ever_held());
    balanced(p);
    TEST_ASSERT_EQUAL_UINT(1, p.locks.releases);
  }
}

void test_login_without_a_key_derivation_never_gives_up_the_locks() {
  Rig rig;
  Probe p(rig);
  p.send(post("/api/login", "{\"password\":5}"));
  p.send(post("/api/login", "{"));
  p.send(post("/api/login", login_body(std::string(65, 'x'))));  // too long
  TEST_ASSERT_EQUAL_UINT(0, p.crypto.held_at_pbkdf2.size());
  TEST_ASSERT_EQUAL_UINT(0, p.locks.releases);
  Rig first(false);  // first boot: nothing to verify against
  Probe q(first);
  TEST_ASSERT_EQUAL_UINT16(401,
                           q.send(post("/api/login", login_body("whatever pw"))).status);
  TEST_ASSERT_EQUAL_UINT(0, q.locks.releases);
}

void test_failed_logins_still_lock_out_with_the_locks_released() {
  Rig rig;
  Probe p(rig);
  for (int i = 0; i < 5; ++i) {
    p.send(post("/api/login", login_body("wrong password")));
  }
  const Reply a = p.send(post("/api/login", login_body(kAdminPassword)));
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  TEST_ASSERT_EQUAL_UINT(5, p.crypto.held_at_pbkdf2.size());  // none while locked
  TEST_ASSERT_FALSE(p.crypto.ever_held());
  balanced(p);
}

// --- password change ---------------------------------------------------------

void test_password_change_runs_both_derivations_without_the_locks() {
  Rig rig;
  Probe p(rig);
  const std::string tok = rig.new_session();
  const std::string other = rig.new_session();
  const Reply a = p.send(
      put("/api/auth/password", change_body(kAdminPassword, "brand new pw 1"))
          .session(tok));
  TEST_ASSERT_EQUAL_UINT16(204, a.status);
  TEST_ASSERT_EQUAL_UINT(2, p.crypto.held_at_pbkdf2.size());
  TEST_ASSERT_FALSE(p.crypto.ever_held());
  balanced(p);
  TEST_ASSERT_TRUE(stored_is(rig, "brand new pw 1"));
  TEST_ASSERT_TRUE(rig.sessions.alive(tok, rig.clock.now_us()));
  TEST_ASSERT_FALSE(rig.sessions.alive(other, rig.clock.now_us()));
}

void test_password_change_refuses_when_the_record_changed_meanwhile() {
  Rig rig;
  Probe p(rig);
  // Another change lands while the new key is derived (second release).
  auth::fakes::FakeRandom rnd(11);
  const auto elsewhere = auth::make_record("changed elsewhere", rig.soft_crypto, rnd);
  const auto bytes = auth::serialize(*elsewhere);
  p.locks.during_release = [&] {
    if (p.locks.releases == 2) {
      rig.settings.update(settings::AuthPatch{bytes.data(), bytes.size()});
    }
  };
  const std::string tok = rig.new_session();
  const Reply a = p.send(
      put("/api/auth/password", change_body(kAdminPassword, "brand new pw 1"))
          .session(tok));
  TEST_ASSERT_EQUAL_UINT16(409, a.status);
  EQ_STR("busy", a.err());
  TEST_ASSERT_TRUE(stored_is(rig, "changed elsewhere"));
  TEST_ASSERT_FALSE(stored_is(rig, "brand new pw 1"));
  TEST_ASSERT_TRUE(rig.sessions.alive(tok, rig.clock.now_us()));
  balanced(p);
}

void test_password_change_with_a_wrong_current_derives_once() {
  Rig rig;
  Probe p(rig);
  const Reply a = p.send(put("/api/auth/password",
                             change_body("wrong current", "brand new pw 1"))
                             .session(rig.new_session()));
  TEST_ASSERT_EQUAL_UINT16(403, a.status);
  TEST_ASSERT_EQUAL_UINT(1, p.crypto.held_at_pbkdf2.size());
  TEST_ASSERT_FALSE(p.crypto.ever_held());
  TEST_ASSERT_TRUE(stored_is(rig, kAdminPassword));
  balanced(p);
}

// --- setup ---------------------------------------------------------------------

void test_setup_derives_the_admin_key_without_the_locks() {
  Rig rig(false);
  rig.setup.active = true;
  Probe p(rig);
  const Reply a = p.send(post("/api/setup", setup_body("first admin pw")).ap());
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  TEST_ASSERT_EQUAL_UINT(1, p.crypto.held_at_pbkdf2.size());
  TEST_ASSERT_FALSE(p.crypto.ever_held());
  balanced(p);
  TEST_ASSERT_TRUE(stored_is(rig, "first admin pw"));
  TEST_ASSERT_EQUAL_UINT(1, rig.setup.saved.size());
}

void test_setup_without_a_password_change_keeps_the_locks() {
  Rig rig;  // admin exists, the button opened setup
  rig.setup.active = true;
  Probe p(rig);
  const Reply a = p.send(
      post("/api/setup", "{\"ssid\":\"Home\",\"psk\":\"my-wifi-psk\"}").ap());
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  TEST_ASSERT_EQUAL_UINT(0, p.locks.releases);
}

void test_setup_window_closing_during_the_derivation_stores_nothing() {
  Rig rig(false);
  rig.setup.active = true;
  Probe p(rig);
  p.locks.during_release = [&] { rig.setup.active = false; };
  const unsigned writes = rig.store.writes();
  const Reply a = p.send(post("/api/setup", setup_body("first admin pw")).ap());
  TEST_ASSERT_EQUAL_UINT16(403, a.status);
  EQ_STR("forbidden", a.err());
  TEST_ASSERT_EQUAL_UINT(writes, rig.store.writes());
  TEST_ASSERT_TRUE(rig.setup.saved.empty());
  TEST_ASSERT_EQUAL_UINT(0, rig.settings.auth().len);
  balanced(p);
}

void test_an_admin_password_set_meanwhile_is_not_replaced_by_setup() {
  Rig rig(false);
  rig.setup.active = true;
  Probe p(rig);
  auth::fakes::FakeRandom rnd(12);
  const auto theirs = auth::make_record("already there", rig.soft_crypto, rnd);
  const auto bytes = auth::serialize(*theirs);
  p.locks.during_release = [&] {
    rig.settings.update(settings::AuthPatch{bytes.data(), bytes.size()});
  };
  const Reply a = p.send(post("/api/setup", setup_body("first admin pw")).ap());
  TEST_ASSERT_EQUAL_UINT16(409, a.status);
  TEST_ASSERT_TRUE(stored_is(rig, "already there"));
  TEST_ASSERT_TRUE(rig.setup.saved.empty());
  TEST_ASSERT_EQUAL_UINT(0, rig.changes.count(ConfigGroup::Net));
}

// --- unusable admin record ---------------------------------------------------

// A record whose bytes decode but fail the policy (iterations out of range).
void store_unusable_record(Rig& rig) {
  std::array<uint8_t, auth::kRecordSize> junk{};
  junk.fill(0x5A);
  rig.settings.update(settings::AuthPatch{junk.data(), junk.size()});
}

Reply hello(Rig& rig) { return rig.send(get("/api/hello")); }

bool flag(const Reply& r, std::string_view key) {
  json::Document d;
  TEST_ASSERT_TRUE(d.parse(r.body).ok());
  return d.root().get(key).as_bool().value();
}

void test_hello_reports_a_stored_but_unusable_record() {
  Rig rig(false);
  store_unusable_record(rig);
  const Reply a = hello(rig);
  TEST_ASSERT_FALSE(flag(a, "admin_set"));  // the setup form asks for a new one
  TEST_ASSERT_TRUE(flag(a, "auth_fault"));
  Rig ok;
  TEST_ASSERT_TRUE(flag(hello(ok), "admin_set"));
  TEST_ASSERT_FALSE(flag(hello(ok), "auth_fault"));
}

void test_hello_reports_the_fault_the_net_side_saw() {
  Rig rig(false);  // record absent in memory: load failed (corrupt blob)
  rig.setup.fault = true;
  const Reply a = hello(rig);
  TEST_ASSERT_TRUE(flag(a, "auth_fault"));
  TEST_ASSERT_FALSE(flag(a, "admin_set"));
}

void test_login_with_an_unusable_record_is_refused_without_a_lockout() {
  Rig rig(false);
  store_unusable_record(rig);
  for (int i = 0; i < 8; ++i) {
    const Reply a = rig.send(post("/api/login", login_body("anything goes")));
    TEST_ASSERT_EQUAL_UINT16(401, a.status);
  }
  TEST_ASSERT_EQUAL_UINT32(0, rig.guard.global_failures());
}

void test_button_opened_setup_repairs_an_unusable_record() {
  Rig rig(false);
  store_unusable_record(rig);
  rig.setup.active = true;
  const Reply a = rig.send(post("/api/setup", setup_body("repaired admin")).ap());
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  TEST_ASSERT_TRUE(stored_is(rig, "repaired admin"));
  TEST_ASSERT_FALSE(flag(hello(rig), "auth_fault"));
}

// Decoded PSK and MQTT password live here while a PUT is parsed.
void test_scratch_is_wiped_when_it_goes_away() {
  alignas(api::Scratch) unsigned char storage[sizeof(api::Scratch)];
  auto* s = new (storage) api::Scratch();
  for (size_t i = 0; i < api::Scratch::kSlots; ++i) {
    char* slot = s->take();
    TEST_ASSERT_NOT_NULL(slot);
    for (size_t k = 0; k + 1 < api::Scratch::kCap; ++k) slot[k] = 'x';
    slot[api::Scratch::kCap - 1] = '\0';
  }
  TEST_ASSERT_NULL(s->take());
  s->~Scratch();
  const unsigned char* slots = storage + offsetof(api::Scratch, slot);
  for (size_t i = 0; i < sizeof s->slot; ++i) {
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, slots[i], "secret left behind");
  }
}

// --- clock boundaries -----------------------------------------------------------

// Lockout, Retry-After and both session limits from clocks that start where
// 32 bit milliseconds and signed 64 bit microseconds wrap.
void run_session_timeline(uint64_t start) {
  Rig rig;
  rig.clock.advance_us(start);
  for (int i = 0; i < 5; ++i) {
    TEST_ASSERT_EQUAL_UINT16(401, rig.send(post("/api/login", login_body("wrong password"))).status);
  }
  const Reply locked = rig.send(post("/api/login", login_body(kAdminPassword)));
  TEST_ASSERT_EQUAL_UINT16(429, locked.status);
  TEST_ASSERT_EQUAL_UINT32(5, locked.retry_after);
  rig.clock.advance_us(5 * kSec - 1);
  TEST_ASSERT_EQUAL_UINT16(429, rig.send(post("/api/login", login_body(kAdminPassword))).status);
  rig.clock.advance_us(1);
  const Reply ok = rig.send(post("/api/login", login_body(kAdminPassword)));
  TEST_ASSERT_EQUAL_UINT16(204, ok.status);
  const std::string tok = ok.set_cookie.substr(4, 32);
  rig.clock.advance_us(30 * 60 * kSec - 1);
  TEST_ASSERT_TRUE(rig.sessions.alive(tok, rig.clock.now_us()));
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(tok)).status);
  rig.clock.advance_us(30 * 60 * kSec);
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(get("/api/state").session(tok)).status);
}

void test_lockout_and_sessions_across_clock_boundaries() {
  run_session_timeline(0);
  run_session_timeline((1ull << 32) * 1000ull - 60 * kSec);
  run_session_timeline((1ull << 63) - 60 * kSec);
}

}  // namespace

void run_lock_tests() {
  RUN_TEST(test_lockout_and_sessions_across_clock_boundaries);
  RUN_TEST(test_scratch_is_wiped_when_it_goes_away);
  RUN_TEST(test_login_derives_the_key_without_the_locks);
  RUN_TEST(test_login_without_a_key_derivation_never_gives_up_the_locks);
  RUN_TEST(test_failed_logins_still_lock_out_with_the_locks_released);
  RUN_TEST(test_password_change_runs_both_derivations_without_the_locks);
  RUN_TEST(test_password_change_refuses_when_the_record_changed_meanwhile);
  RUN_TEST(test_password_change_with_a_wrong_current_derives_once);
  RUN_TEST(test_setup_derives_the_admin_key_without_the_locks);
  RUN_TEST(test_setup_without_a_password_change_keeps_the_locks);
  RUN_TEST(test_setup_window_closing_during_the_derivation_stores_nothing);
  RUN_TEST(test_an_admin_password_set_meanwhile_is_not_replaced_by_setup);
  RUN_TEST(test_hello_reports_a_stored_but_unusable_record);
  RUN_TEST(test_hello_reports_the_fault_the_net_side_saw);
  RUN_TEST(test_login_with_an_unusable_record_is_refused_without_a_lockout);
  RUN_TEST(test_button_opened_setup_repairs_an_unusable_record);
}
