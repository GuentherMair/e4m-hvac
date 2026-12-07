#include <unity.h>

#include <string>

#include "api_rig.hpp"
#include "api_suites.hpp"
#include "e4m/logbus/redact.hpp"

using namespace apitest;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

std::string pw_body(const std::string& pw) {
  return "{\"password\":\"" + pw + "\"}";
}

Reply login(Rig& rig, const std::string& pw) {
  return rig.send(post("/api/login", pw_body(pw)));
}

// The token out of "sid=<32 hex>; ...".
std::string token_of(const Reply& r) {
  TEST_ASSERT_TRUE(r.set_cookie.rfind("sid=", 0) == 0);
  return r.set_cookie.substr(4, 32);
}

bool is_hex32(const std::string& s) {
  if (s.size() != 32) return false;
  for (char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

void test_login_success_sets_the_cookie() {
  Rig rig;
  const Reply a = login(rig, kAdminPassword);
  TEST_ASSERT_EQUAL_UINT16(204, a.status);
  TEST_ASSERT_TRUE(a.body.empty());
  TEST_ASSERT_TRUE(is_hex32(token_of(a)));
  TEST_ASSERT_EQUAL_STRING(
      ("sid=" + token_of(a) + "; HttpOnly; SameSite=Strict; Path=/").c_str(),
      a.set_cookie.c_str());
  TEST_ASSERT_EQUAL_UINT(1, rig.sessions.size());
  TEST_ASSERT_EQUAL_UINT32(0, rig.guard.global_failures());
  // The cookie really opens protected routes.
  const Reply s = rig.send(get("/api/state").session(token_of(a)));
  TEST_ASSERT_EQUAL_UINT16(200, s.status);
}

// The other tests use a fast stand-in for PBKDF2; this one runs the real
// derivation end to end once.
void test_login_with_the_real_key_derivation() {
  Rig rig(false);
  auth::fakes::SoftCrypto real;
  auth::fakes::FakeRandom rnd(5);
  const auto rec = auth::make_record("real pbkdf2 pw", real, rnd);
  const auto bytes = auth::serialize(*rec);
  rig.settings.update(settings::AuthPatch{bytes.data(), bytes.size()});
  api::Api api(api::ApiDeps{rig.clock, rig.sessions, rig.guard, real, rig.random,
                            rig.settings, rig.setup, rig.wifi, rig.logs,
                            rig.debug, rig.system, rig.state, rig.commands,
                            &rig.ota, &rig.log,
                            api::BuildInfo{"1", "en", kProject}});
  auto send = [&](const std::string& pw) {
    const Req q = post("/api/login", pw_body(pw));
    api::Response resp;
    api.handle(q.view(), resp);
    return resp.status;
  };
  TEST_ASSERT_EQUAL_UINT16(401, send("real pbkdf2 px"));
  TEST_ASSERT_EQUAL_UINT16(204, send("real pbkdf2 pw"));
}

void test_every_login_gets_a_fresh_token() {
  Rig rig;
  const std::string a = token_of(login(rig, kAdminPassword));
  const std::string b = token_of(login(rig, kAdminPassword));
  TEST_ASSERT_TRUE(a != b);
  TEST_ASSERT_EQUAL_UINT(2, rig.sessions.size());
}

void test_login_needs_the_csrf_header_and_json() {
  Rig rig;
  const Reply a = rig.send(post("/api/login", pw_body(kAdminPassword)).no_csrf());
  TEST_ASSERT_EQUAL_UINT16(403, a.status);
  EQ_STR("csrf", a.err());
  TEST_ASSERT_EQUAL_UINT(0, rig.sessions.size());
  TEST_ASSERT_EQUAL_INT(0, rig.crypto.pbkdf2_calls);
  const Reply b = rig.send(
      post("/api/login", pw_body(kAdminPassword)).type("text/plain"));
  TEST_ASSERT_EQUAL_UINT16(400, b.status);
  TEST_ASSERT_EQUAL_UINT(0, rig.sessions.size());
}

void test_wrong_password_is_401_and_logged_without_the_password() {
  Rig rig;
  rig.secrets.push_back("hunter2hunter2");
  const Reply a = login(rig, "hunter2hunter2");
  TEST_ASSERT_EQUAL_UINT16(401, a.status);
  EQ_STR("auth", a.err());
  TEST_ASSERT_TRUE(a.set_cookie.empty());
  TEST_ASSERT_EQUAL_UINT(0, rig.sessions.size());
  TEST_ASSERT_EQUAL_UINT32(1, rig.guard.global_failures());
  TEST_ASSERT_TRUE(rig.log.contains("login failed"));
}

struct BadLogin {
  const char* body;
  uint16_t status;
  const char* code;
};

void test_malformed_login_bodies_are_not_password_attempts() {
  const BadLogin cases[] = {
      {"{}", 400, "invalid"},
      {"{\"password\":1}", 400, "invalid"},
      {"{\"password\":null}", 400, "invalid"},
      {"{\"password\":true}", 400, "invalid"},
      {"{\"password\":[\"x\"]}", 400, "invalid"},
      {"{\"pass\":\"x\"}", 400, "invalid"},
      {"[]", 400, "invalid"},
      {"\"x\"", 400, "invalid"},
      {"{\"password\":\"a\",\"password\":\"b\"}", 400, "json"},
      {"{\"password\":\"a\"", 400, "json"},
      {"not json", 400, "json"},
      {"{\"password\":\"\xff\"}", 400, "json"},
  };
  for (const BadLogin& c : cases) {
    Rig rig;
    const Reply a = rig.send(post("/api/login", c.body));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.status, a.status, c.body);
    EQ_STR(c.code, a.err());
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, rig.guard.global_failures(), c.body);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, rig.crypto.pbkdf2_calls, c.body);
    TEST_ASSERT_EQUAL_UINT(0, rig.sessions.size());
  }
}

void test_unusable_passwords_count_as_failed_attempts() {
  const std::string long65(65, 'a');
  const std::string long1500(1500, 'b');  // just under the public body cap
  const char* bodies[] = {"{\"password\":\"\"}", "{\"password\":\"a\\u0000b\"}",
                          "{\"password\":\"\\u0000\"}"};
  Rig rig;
  unsigned expect = 0;
  for (const char* b : bodies) {
    const Reply a = rig.send(post("/api/login", b));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(401, a.status, b);
    TEST_ASSERT_EQUAL_UINT32(++expect, rig.guard.global_failures());
  }
  TEST_ASSERT_EQUAL_UINT16(401, login(rig, long65).status);
  TEST_ASSERT_EQUAL_UINT32(++expect, rig.guard.global_failures());
  TEST_ASSERT_EQUAL_UINT16(401, login(rig, long1500).status);
  TEST_ASSERT_EQUAL_UINT32(++expect, rig.guard.global_failures());
  // None of them cost a key derivation or opened a session.
  TEST_ASSERT_EQUAL_UINT(0, rig.sessions.size());
}

void test_exactly_64_byte_password_roundtrip() {
  Rig rig(false);
  const std::string pw(64, 'p');
  rig.secrets.push_back(pw);
  fakes::ApiFastCrypto c;
  auth::fakes::FakeRandom r(3);
  const auto rec = auth::make_record(pw, c, r);
  const auto bytes = auth::serialize(*rec);
  rig.settings.update(settings::AuthPatch{bytes.data(), bytes.size()});
  TEST_ASSERT_EQUAL_UINT16(204, login(rig, pw).status);
  TEST_ASSERT_EQUAL_UINT16(401, login(rig, pw + "x").status);
}

void test_login_without_an_admin_password_never_locks() {
  Rig rig(false);
  for (int i = 0; i < 12; ++i) {
    const Reply a = login(rig, "whatever1234");
    TEST_ASSERT_EQUAL_UINT16(401, a.status);
  }
  TEST_ASSERT_EQUAL_UINT32(0, rig.guard.global_failures());
  TEST_ASSERT_EQUAL_INT(0, rig.crypto.pbkdf2_calls);
  TEST_ASSERT_EQUAL_UINT(0, rig.sessions.size());
}

void test_lockout_timing_with_a_fake_clock() {
  Rig rig;
  for (int i = 0; i < 5; ++i) {
    TEST_ASSERT_EQUAL_UINT16(401, login(rig, "wrong-password").status);
  }
  const int hashed = rig.crypto.pbkdf2_calls;
  TEST_ASSERT_EQUAL_INT(5, hashed);

  // Locked: even the right password gets 429, and nothing is hashed.
  Reply a = login(rig, kAdminPassword);
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  EQ_STR("locked", a.err());
  TEST_ASSERT_EQUAL_UINT32(5, a.retry_after);
  TEST_ASSERT_TRUE(a.set_cookie.empty());
  TEST_ASSERT_EQUAL_INT(hashed, rig.crypto.pbkdf2_calls);

  rig.clock.advance_us(4 * kSec);
  a = login(rig, kAdminPassword);
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  TEST_ASSERT_EQUAL_UINT32(1, a.retry_after);
  rig.clock.advance_us(kSec - 1);
  TEST_ASSERT_EQUAL_UINT16(429, login(rig, kAdminPassword).status);
  rig.clock.advance_us(1);

  // Lock over: a wrong guess locks again for twice as long.
  TEST_ASSERT_EQUAL_UINT16(401, login(rig, "wrong-password").status);
  a = login(rig, kAdminPassword);
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  TEST_ASSERT_EQUAL_UINT32(10, a.retry_after);
  rig.clock.advance_us(10 * kSec);
  TEST_ASSERT_EQUAL_UINT16(401, login(rig, "wrong-password").status);
  TEST_ASSERT_EQUAL_UINT32(20, login(rig, kAdminPassword).retry_after);

  // A correct login after the lock resets everything.
  rig.clock.advance_us(20 * kSec);
  TEST_ASSERT_EQUAL_UINT16(204, login(rig, kAdminPassword).status);
  TEST_ASSERT_EQUAL_UINT32(0, rig.guard.global_failures());
  for (int i = 0; i < 4; ++i) {
    TEST_ASSERT_EQUAL_UINT16(401, login(rig, "wrong-password").status);
  }
  TEST_ASSERT_EQUAL_UINT16(204, login(rig, kAdminPassword).status);  // not locked
}

void test_lockout_is_capped_at_five_minutes() {
  Rig rig;
  for (int i = 0; i < 5; ++i) login(rig, "wrong-password");
  uint32_t last = 0;
  for (int i = 0; i < 9; ++i) {
    const uint32_t wait = login(rig, kAdminPassword).retry_after;
    TEST_ASSERT_TRUE(wait >= last);
    TEST_ASSERT_TRUE(wait <= 300);
    last = wait;
    rig.clock.advance_us(uint64_t{wait} * kSec);
    login(rig, "wrong-password");
  }
  TEST_ASSERT_EQUAL_UINT32(300, login(rig, kAdminPassword).retry_after);
}

void test_lockout_blocks_malformed_requests_too() {
  Rig rig;
  for (int i = 0; i < 5; ++i) login(rig, "wrong-password");
  const Reply a = rig.send(post("/api/login", "garbage"));
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
}

void test_session_idle_expiry() {
  Rig rig;
  const std::string tok = token_of(login(rig, kAdminPassword));
  const uint64_t idle = auth::kSessionIdleUs;
  rig.clock.advance_us(idle - 1);
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(tok)).status);
  // Use refreshed the idle timer.
  rig.clock.advance_us(idle - 1);
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(tok)).status);
  rig.clock.advance_us(idle);
  const Reply a = rig.send(get("/api/state").session(tok));
  TEST_ASSERT_EQUAL_UINT16(401, a.status);
  EQ_STR("auth", a.err());
}

void test_session_absolute_expiry_even_when_active() {
  Rig rig;
  const std::string tok = token_of(login(rig, kAdminPassword));
  const uint64_t step = 10 * 60 * kSec;
  uint64_t t = 0;
  while (t + step < auth::kSessionAbsoluteUs) {
    rig.clock.advance_us(step);
    t += step;
    TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(tok)).status);
  }
  rig.clock.advance_us(auth::kSessionAbsoluteUs - t);
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(get("/api/state").session(tok)).status);
}

void test_expired_session_does_not_authorize_writes() {
  Rig rig;
  const std::string tok = token_of(login(rig, kAdminPassword));
  rig.clock.advance_us(auth::kSessionIdleUs);
  TEST_ASSERT_EQUAL_UINT16(
      401, rig.send(post("/api/reboot").session(tok)).status);
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
}

void test_only_four_sessions_the_oldest_is_evicted() {
  Rig rig;
  std::string t[5];
  for (int i = 0; i < 5; ++i) {
    t[i] = token_of(login(rig, kAdminPassword));
    rig.clock.advance_us(kSec);
  }
  TEST_ASSERT_EQUAL_UINT(4, rig.sessions.size());
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(get("/api/state").session(t[0])).status);
  for (int i = 1; i < 5; ++i) {
    TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(t[i])).status);
  }
}

void test_logout_revokes_and_clears_the_cookie() {
  Rig rig;
  const std::string tok = token_of(login(rig, kAdminPassword));
  const std::string other = token_of(login(rig, kAdminPassword));
  const Reply a = rig.send(post("/api/logout").session(tok));
  TEST_ASSERT_EQUAL_UINT16(204, a.status);
  TEST_ASSERT_TRUE(a.set_cookie.rfind("sid=;", 0) == 0);
  TEST_ASSERT_TRUE(a.set_cookie.find("Max-Age=0") != std::string::npos);
  TEST_ASSERT_TRUE(a.set_cookie.find("HttpOnly") != std::string::npos);
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(get("/api/state").session(tok)).status);
  // Only that session died.
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(other)).status);
  // Logging out twice: the second one is simply unauthenticated.
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(post("/api/logout").session(tok)).status);
}

void test_logout_needs_a_session_and_csrf() {
  Rig rig;
  const std::string tok = token_of(login(rig, kAdminPassword));
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(post("/api/logout")).status);
  TEST_ASSERT_EQUAL_UINT16(
      403, rig.send(post("/api/logout").session(tok).no_csrf()).status);
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(tok)).status);
  const Reply g = rig.send(get("/api/logout").session(tok));
  TEST_ASSERT_EQUAL_UINT16(405, g.status);
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(tok)).status);
}

void test_hostile_cookies_never_authenticate() {
  Rig rig;
  const std::string tok = token_of(login(rig, kAdminPassword));
  const std::string bad[] = {
      "sid=" + tok + "; sid=" + tok,          // duplicate
      "sid=" + tok + "; sid=0000",            // ambiguous
      "SID=" + tok,                           // name is case sensitive
      "xsid=" + tok,
      "sid=" + tok + "0",
      "sid=" + tok.substr(1),
      "sid=" + std::string(tok.size(), 'G'),
      "sid=\"" + tok + "\"",
      "sid=" + tok + "\r\nX: y",
      "sid=" + tok + std::string(5000, ' '),  // oversize header
      "sid=%" + tok.substr(1),
      std::string(),
  };
  for (const std::string& c : bad) {
    Req r = get("/api/state");
    r.cookie = c;
    const Reply a = rig.send(r);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(401, a.status, c.substr(0, 40).c_str());
  }
  // The same token in a well-formed header with other cookies is fine.
  Req ok = get("/api/state");
  ok.cookie = "a=b; sid=" + tok + "; c=d";
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(ok).status);
}

// --- password change -------------------------------------------------------

Reply change(Rig& rig, const std::string& tok, const std::string& body) {
  return rig.send(put("/api/auth/password", body).session(tok));
}

std::string change_body(const std::string& cur, const std::string& nw) {
  return "{\"current\":\"" + cur + "\",\"new\":\"" + nw + "\"}";
}

void test_password_change_success() {
  Rig rig;
  rig.secrets.push_back("brand new secret");
  const std::string mine = token_of(login(rig, kAdminPassword));
  const std::string other = token_of(login(rig, kAdminPassword));
  const unsigned writes = rig.store.writes();
  const Reply a = change(rig, mine, change_body(kAdminPassword, "brand new secret"));
  TEST_ASSERT_EQUAL_UINT16(204, a.status);
  TEST_ASSERT_EQUAL_UINT(writes + 1, rig.store.writes());
  TEST_ASSERT_EQUAL_UINT(1, rig.changes.count(ConfigGroup::Auth));
  // Other sessions die, the caller's survives.
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/state").session(mine)).status);
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(get("/api/state").session(other)).status);
  // The old password is gone, the new one works.
  TEST_ASSERT_EQUAL_UINT16(401, login(rig, kAdminPassword).status);
  TEST_ASSERT_EQUAL_UINT16(204, login(rig, "brand new secret").status);
  TEST_ASSERT_TRUE(rig.log.contains("password changed"));
}

void test_password_change_wrong_current() {
  Rig rig;
  const std::string tok = token_of(login(rig, kAdminPassword));
  const unsigned writes = rig.store.writes();
  const Reply a = change(rig, tok, change_body("not the password", "another secret"));
  TEST_ASSERT_EQUAL_UINT16(403, a.status);
  EQ_STR("forbidden", a.err());
  EQ_STR("current", a.field());
  TEST_ASSERT_EQUAL_UINT(writes, rig.store.writes());
  TEST_ASSERT_EQUAL_UINT16(204, login(rig, kAdminPassword).status);  // unchanged
}

void test_password_change_attempts_count_toward_the_lockout() {
  Rig rig;
  const std::string tok = token_of(login(rig, kAdminPassword));
  for (int i = 0; i < 5; ++i) {
    TEST_ASSERT_EQUAL_UINT16(
        403, change(rig, tok, change_body("guess guess", "another secret")).status);
  }
  const Reply a = change(rig, tok, change_body(kAdminPassword, "another secret"));
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  TEST_ASSERT_TRUE(a.retry_after >= 1);
  // The lock also stops logins.
  TEST_ASSERT_EQUAL_UINT16(429, login(rig, kAdminPassword).status);
  rig.clock.advance_us(5 * kSec);
  TEST_ASSERT_EQUAL_UINT16(204, change(rig, tok, change_body(kAdminPassword, "another secret")).status);
}

void test_password_policy_errors_leave_everything_untouched() {
  struct C {
    std::string nw;
    const char* code;
  };
  const C cases[] = {
      {"", "length"},
      {"short", "length"},
      {"1234567", "length"},
      {std::string(65, 'x'), "length"},
      {std::string(500, 'x'), "length"},
      {"bad\\u0001chars!", "format"},
      {"bad\\u0000chars!", "format"},
      {"tab\\there!!", "format"},
  };
  for (const C& c : cases) {
    Rig rig;
    const std::string tok = rig.new_session();
    const Reply a = change(rig, tok, change_body(kAdminPassword, c.nw));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, c.nw.c_str());
    EQ_STR(c.code, a.err());
    EQ_STR("new", a.field());
    TEST_ASSERT_EQUAL_UINT(0, rig.changes.count());
    TEST_ASSERT_EQUAL_UINT(1, rig.sessions.size());
  }
}

void test_password_length_boundaries() {
  for (size_t n : {size_t{8}, size_t{64}}) {
    Rig rig;
    const std::string tok = rig.new_session();
    const std::string nw(n, 'z');
    rig.secrets.push_back(nw);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(
        204, change(rig, tok, change_body(kAdminPassword, nw)).status, "ok");
  }
}

void test_password_change_bad_bodies() {
  const BadLogin cases[] = {
      {"{}", 400, "invalid"},
      {"{\"current\":\"x\"}", 400, "invalid"},
      {"{\"new\":\"x\"}", 400, "invalid"},
      {"{\"current\":1,\"new\":\"abcdefgh\"}", 400, "invalid"},
      {"{\"current\":\"correct horse\",\"new\":null}", 400, "invalid"},
      {"{\"current\":\"correct horse\",\"new\":[]}", 400, "invalid"},
      {"{\"current\":\"a\",\"current\":\"b\",\"new\":\"cccccccc\"}", 400, "json"},
      {"[\"current\"]", 400, "invalid"},
  };
  for (const BadLogin& c : cases) {
    Rig rig;
    const Reply a = change(rig, rig.new_session(), c.body);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.status, a.status, c.body);
    EQ_STR(c.code, a.err());
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.changes.count(), c.body);
  }
}

void test_password_change_needs_session_and_csrf() {
  Rig rig;
  const std::string body = change_body(kAdminPassword, "another secret");
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(put("/api/auth/password", body)).status);
  TEST_ASSERT_EQUAL_UINT16(
      403, rig.send(put("/api/auth/password", body).session(rig.new_session()).no_csrf()).status);
  TEST_ASSERT_EQUAL_UINT(0, rig.changes.count());
  TEST_ASSERT_EQUAL_INT(0, rig.crypto.pbkdf2_calls);
}

// --- lockout per source ------------------------------------------------------

Reply login_from(Rig& rig, const std::string& peer, const std::string& pw) {
  return rig.send(post("/api/login", pw_body(pw)).from(peer));
}

std::string host(int i) { return "192.168.1." + std::to_string(i); }

// `n` wrong passwords, at most 4 per source, so only the backstop can lock.
void spread_failures(Rig& rig, int n, int first = 100) {
  for (int i = 0; i < n; ++i) {
    TEST_ASSERT_EQUAL_UINT16(
        401, login_from(rig, host(first + i / 4), "wrong-password").status);
  }
}

void test_one_source_cannot_lock_out_another() {
  Rig rig;
  for (int i = 0; i < 5; ++i) login_from(rig, host(66), "wrong-password");
  TEST_ASSERT_EQUAL_UINT16(429, login_from(rig, host(66), kAdminPassword).status);
  TEST_ASSERT_EQUAL_UINT16(204, login_from(rig, host(2), kAdminPassword).status);
  // The owner's success does not free the guesser.
  TEST_ASSERT_EQUAL_UINT16(429, login_from(rig, host(66), kAdminPassword).status);
}

void test_the_backstop_locks_everyone_before_any_key_derivation() {
  Rig rig;
  spread_failures(rig, 19);
  TEST_ASSERT_EQUAL_UINT16(204, login_from(rig, host(2), kAdminPassword).status);
  spread_failures(rig, 20, 120);  // the success restarted the count
  const int hashed = rig.crypto.pbkdf2_calls;
  const Reply a = login_from(rig, host(2), kAdminPassword);
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  TEST_ASSERT_EQUAL_UINT32(5, a.retry_after);
  TEST_ASSERT_EQUAL_INT(hashed, rig.crypto.pbkdf2_calls);
  rig.clock.advance_us(5 * kSec);
  TEST_ASSERT_EQUAL_UINT16(204, login_from(rig, host(2), kAdminPassword).status);
}

void test_a_persistent_source_never_locks_everyone() {
  Rig rig;
  for (int i = 0; i < 100; ++i) {
    TEST_ASSERT_EQUAL_UINT16(
        401, login_from(rig, host(66), "wrong-password").status);
    rig.clock.advance_us(300 * kSec);
  }
  login_from(rig, host(66), "wrong-password");  // locked again right now
  TEST_ASSERT_EQUAL_UINT16(204, login_from(rig, host(2), kAdminPassword).status);
}

void test_password_change_uses_the_same_per_source_guard() {
  Rig rig;
  const std::string tok = rig.new_session();
  for (int i = 0; i < 5; ++i) login_from(rig, host(66), "wrong-password");
  const std::string body = change_body(kAdminPassword, "another secret");
  const Reply locked = rig.send(
      put("/api/auth/password", body).session(tok).from(host(66)));
  TEST_ASSERT_EQUAL_UINT16(429, locked.status);
  TEST_ASSERT_EQUAL_UINT32(5, locked.retry_after);
  TEST_ASSERT_EQUAL_UINT16(
      204, rig.send(put("/api/auth/password", body).session(tok).from(host(2))).status);
}

void test_button_hold_clears_every_lockout_and_the_setup_limit() {
  Rig rig;
  for (int i = 0; i < 12; ++i) {
    login_from(rig, host(66), "wrong-password");
    rig.clock.advance_us(300 * kSec);
  }
  login_from(rig, host(66), "wrong-password");
  spread_failures(rig, 15);  // 20 counted (5 of them host 66): the backstop
  rig.setup.active = true;
  const Req setup = post("/api/setup", "{}").ap();
  for (int i = 0; i < 5; ++i) rig.send(setup);
  TEST_ASSERT_EQUAL_UINT16(429, rig.send(setup).status);
  TEST_ASSERT_EQUAL_UINT16(429, login_from(rig, host(66), kAdminPassword).status);
  TEST_ASSERT_EQUAL_UINT16(429, login_from(rig, host(2), kAdminPassword).status);

  rig.api.clear_lockouts();
  EQ_STR("lockouts cleared (button)", rig.log.entries.back().text);
  TEST_ASSERT_EQUAL_UINT32(0, rig.guard.global_failures());
  TEST_ASSERT_EQUAL_UINT16(400, rig.send(setup).status);
  TEST_ASSERT_EQUAL_UINT16(204, login_from(rig, host(66), kAdminPassword).status);
  TEST_ASSERT_EQUAL_UINT16(204, login_from(rig, host(2), kAdminPassword).status);
}

// --- audit lines ------------------------------------------------------------

std::string last_line(const Rig& rig) { return rig.log.entries.back().text; }

void check_unredacted(const Rig& rig) {
  for (const auto& e : rig.log.entries) {
    std::string copy = e.text;
    logbus::redact(copy.data(), copy.size());
    EQ_STR(e.text, copy);
  }
}

void test_failed_logins_are_logged_with_source_and_lock() {
  Rig rig;
  rig.secrets.push_back("hunter2hunter2");
  auto fail = [&](const std::string& peer) {
    rig.clock.advance_us(5 * kSec);  // past the line throttle and a first lock
    TEST_ASSERT_EQUAL_UINT16(401, login_from(rig, peer, "hunter2hunter2").status);
  };
  fail(host(66));
  EQ_STR("login failed from 192.168.1.66", last_line(rig));
  TEST_ASSERT_TRUE(rig.log.entries.back().level == api::LogLevel::Warn);
  for (int i = 0; i < 4; ++i) fail(host(66));
  EQ_STR("login failed from 192.168.1.66, source lock", last_line(rig));
  rig.clock.advance_us(300 * kSec);
  spread_failures(rig, 14);
  rig.clock.advance_us(60 * kSec);
  fail("");
  EQ_STR("login failed from unknown, global lock", last_line(rig));
  rig.clock.advance_us(60 * kSec);
  fail(host(66));  // past its 5th: the backstop no longer counts it
  EQ_STR("login failed from 192.168.1.66, source lock", last_line(rig));
  for (int i = 0; i < 5; ++i) {
    rig.clock.advance_us(60 * kSec);
    fail(host(7));
  }
  EQ_STR("login failed from 192.168.1.7, source and global lock", last_line(rig));
  check_unredacted(rig);
}

void test_failed_password_checks_are_logged_with_source() {
  Rig rig;
  const std::string tok = rig.new_session();
  const std::string body = change_body("guess guess", "another secret");
  rig.secrets.push_back("guess guess");
  rig.secrets.push_back("another secret");
  for (int i = 0; i < 5; ++i) {
    rig.clock.advance_us(5 * kSec);
    rig.send(put("/api/auth/password", body).session(tok).from("fe80:0:0:0:1:2:3:4"));
  }
  EQ_STR("password change refused from fe80:0:0:0:1:2:3:4, source lock", last_line(rig));
  EQ_STR("password change refused from fe80:0:0:0:1:2:3:4", rig.log.entries.front().text);
  check_unredacted(rig);
}

// A guesser cannot flush the ring: one plain and one lock line per 5 s.
void test_failed_login_lines_are_throttled_but_a_lock_still_shows() {
  Rig rig;
  for (int i = 0; i < 5; ++i) login_from(rig, host(66), "wrong-password");
  TEST_ASSERT_EQUAL_UINT(2, rig.log.entries.size());
  EQ_STR("login failed from 192.168.1.66", rig.log.entries[0].text);
  EQ_STR("login failed from 192.168.1.66, source lock", rig.log.entries[1].text);
  spread_failures(rig, 14);
  for (int i = 0; i < 4; ++i) login_from(rig, host(7), "wrong-password");
  TEST_ASSERT_EQUAL_UINT(2, rig.log.entries.size());
  for (int i = 0; i < 50; ++i) login_from(rig, host(66), kAdminPassword);  // 429s
  TEST_ASSERT_EQUAL_UINT(2, rig.log.entries.size());
}

}  // namespace

void run_login_tests() {
  RUN_TEST(test_login_success_sets_the_cookie);
  RUN_TEST(test_login_with_the_real_key_derivation);
  RUN_TEST(test_every_login_gets_a_fresh_token);
  RUN_TEST(test_login_needs_the_csrf_header_and_json);
  RUN_TEST(test_wrong_password_is_401_and_logged_without_the_password);
  RUN_TEST(test_malformed_login_bodies_are_not_password_attempts);
  RUN_TEST(test_unusable_passwords_count_as_failed_attempts);
  RUN_TEST(test_exactly_64_byte_password_roundtrip);
  RUN_TEST(test_login_without_an_admin_password_never_locks);
  RUN_TEST(test_lockout_timing_with_a_fake_clock);
  RUN_TEST(test_lockout_is_capped_at_five_minutes);
  RUN_TEST(test_lockout_blocks_malformed_requests_too);
  RUN_TEST(test_session_idle_expiry);
  RUN_TEST(test_session_absolute_expiry_even_when_active);
  RUN_TEST(test_expired_session_does_not_authorize_writes);
  RUN_TEST(test_only_four_sessions_the_oldest_is_evicted);
  RUN_TEST(test_logout_revokes_and_clears_the_cookie);
  RUN_TEST(test_logout_needs_a_session_and_csrf);
  RUN_TEST(test_hostile_cookies_never_authenticate);
  RUN_TEST(test_password_change_success);
  RUN_TEST(test_password_change_wrong_current);
  RUN_TEST(test_password_change_attempts_count_toward_the_lockout);
  RUN_TEST(test_password_policy_errors_leave_everything_untouched);
  RUN_TEST(test_password_length_boundaries);
  RUN_TEST(test_password_change_bad_bodies);
  RUN_TEST(test_password_change_needs_session_and_csrf);
  RUN_TEST(test_one_source_cannot_lock_out_another);
  RUN_TEST(test_the_backstop_locks_everyone_before_any_key_derivation);
  RUN_TEST(test_a_persistent_source_never_locks_everyone);
  RUN_TEST(test_password_change_uses_the_same_per_source_guard);
  RUN_TEST(test_button_hold_clears_every_lockout_and_the_setup_limit);
  RUN_TEST(test_failed_logins_are_logged_with_source_and_lock);
  RUN_TEST(test_failed_password_checks_are_logged_with_source);
  RUN_TEST(test_failed_login_lines_are_throttled_but_a_lock_still_shows);
}
