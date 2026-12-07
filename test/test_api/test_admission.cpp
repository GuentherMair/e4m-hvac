#include <unity.h>

#include <string>
#include <vector>

#include "api_rig.hpp"
#include "api_suites.hpp"
#include "e4m/api/request_guard.hpp"

// What is decided from method, path and headers, before any body byte.
using namespace apitest;
using e4m::api::Admit;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

struct Head {
  api::Admission a;
  uint16_t status = 0;
  std::string error;
  uint32_t retry_after = 0;
};

// The request as the glue has it first: headers only, `length` declared.
Head admit(Rig& rig, Req q, const std::string& length = "100") {
  q.body.clear();
  q.clen = length;
  api::Response resp;
  Head h;
  h.a = rig.api.admit(q.view(), resp);
  h.status = resp.status;
  h.error = std::string(resp.error);
  h.retry_after = resp.retry_after_s;
  // Refused means answered, anything else means not answered yet.
  TEST_ASSERT_EQUAL(h.a.verdict == Admit::Refused, resp.status != 0);
  return h;
}

void expect_refused(const Head& h, uint16_t status, const char* error,
                    const char* what) {
  TEST_ASSERT_TRUE_MESSAGE(h.a.verdict == Admit::Refused, what);
  TEST_ASSERT_EQUAL_UINT16_MESSAGE(status, h.status, what);
  EQ_STR(error, h.error);
}

struct BodyRoute {
  const char* method;
  const char* path;
};
const BodyRoute kSessionBodies[] = {
    {"POST", "/api/logout"},        {"POST", "/api/hvac"},
    {"POST", "/api/hvac/remote_temp"}, {"PUT", "/api/config/net"},
    {"PUT", "/api/config/mqtt"},    {"PUT", "/api/config/unit"},
    {"PUT", "/api/config/env"},     {"PUT", "/api/auth/password"},
    {"PUT", "/api/debug"},          {"POST", "/api/reboot"},
    {"POST", "/api/factory-reset"},
};

Req req_of(const BodyRoute& r) {
  return r.method[1] == 'U' ? put(r.path) : post(r.path);
}

void test_unauthorised_requests_are_refused_from_the_head_alone() {
  Rig rig;
  for (const BodyRoute& r : kSessionBodies) {
    expect_refused(admit(rig, req_of(r), "4096"), 401, "auth", r.path);
    expect_refused(admit(rig, req_of(r).session(rig.new_session()).no_csrf()),
                   403, "csrf", r.path);
  }
  Req ota = post("/api/ota").type("application/octet-stream");
  expect_refused(admit(rig, ota, "1000000"), 401, "auth", "ota");
  expect_refused(admit(rig, post("/api/login").no_csrf()), 403, "csrf",
                 "login");
  expect_refused(admit(rig, post("/api/setup").ap()), 403, "forbidden",
                 "setup window closed");
  rig.setup.active = true;
  expect_refused(admit(rig, post("/api/setup")), 403, "forbidden",
                 "setup from the station side");
  expect_refused(admit(rig, post("/api/setup").ap().no_csrf()), 403, "csrf",
                 "setup without X-E4M");
  TEST_ASSERT_EQUAL_INT(0, rig.crypto.pbkdf2_calls);
}

void test_public_body_routes_get_a_short_deadline() {
  Rig rig;
  rig.setup.active = true;
  for (const Req& q : {post("/api/login"), post("/api/setup").ap()}) {
    const Head h = admit(rig, q);
    TEST_ASSERT_TRUE(h.a.verdict == Admit::ReadBody);
    TEST_ASSERT_EQUAL_UINT64(1'000'000, h.a.body_budget_us);
  }
  for (const BodyRoute& r : kSessionBodies) {
    const Head h = admit(rig, req_of(r).session(rig.new_session()), "4096");
    TEST_ASSERT_TRUE_MESSAGE(h.a.verdict == Admit::ReadBody, r.path);
    TEST_ASSERT_EQUAL_UINT64(3'000'000, h.a.body_budget_us);
  }
}

void test_public_body_routes_have_a_small_cap() {
  Rig rig;
  rig.setup.active = true;
  TEST_ASSERT_EQUAL_UINT(1536, api::kPublicBodyMaxBytes);
  for (const Req& q : {post("/api/login"), post("/api/setup").ap()}) {
    TEST_ASSERT_TRUE(admit(rig, q, "1536").a.verdict == Admit::ReadBody);
    for (const char* n : {"1537", "4096", "99999999999999999999999"}) {
      expect_refused(admit(rig, q, n), 413, "too_large", n);
    }
  }
  const std::string tok = rig.new_session();
  const Req hvac = post("/api/hvac").session(tok);
  TEST_ASSERT_TRUE(admit(rig, hvac, "4096").a.verdict == Admit::ReadBody);
  expect_refused(admit(rig, hvac, "4097"), 413, "too_large", "4097");
  // handle() holds the same line when it gets the body.
  const std::string big = "{\"password\":\"" + std::string(1537 - 15, 'a') +
                          "\"}";
  TEST_ASSERT_EQUAL_UINT(1537, big.size());
  TEST_ASSERT_EQUAL_UINT16(413, rig.send(post("/api/login", big)).status);
  TEST_ASSERT_EQUAL_UINT16(413, rig.send(post("/api/setup", big).ap()).status);
  TEST_ASSERT_EQUAL_UINT32(0, rig.guard.global_failures());
}

// Every character as \u00XX: the longest spelling any client could send.
std::string escaped(const std::string& s) {
  const char* hex = "0123456789abcdef";
  std::string out;
  for (unsigned char c : s) {
    out += "\\u00";
    out += hex[c >> 4];
    out += hex[c & 15];
  }
  return out;
}

void test_the_largest_login_and_setup_requests_fit_the_cap() {
  const std::string admin(64, 'p');
  const std::string setup =
      "{\"ssid\":\"" + escaped(std::string(32, 's')) + "\",\"psk\":\"" +
      escaped(std::string(63, 'k')) + "\",\"hostname\":\"" +
      escaped(std::string(32, 'h')) + "\",\"admin_password\":\"" +
      escaped(admin) + "\"}";
  TEST_ASSERT_TRUE(setup.size() > 1024);
  TEST_ASSERT_TRUE(setup.size() <= api::kPublicBodyMaxBytes);
  Rig rig(false);
  rig.setup.active = true;
  const Reply saved = rig.send(post("/api/setup", setup).ap());
  TEST_ASSERT_EQUAL_UINT16(202, saved.status);

  const std::string login = "{\"password\":\"" + escaped(admin) + "\"}";
  TEST_ASSERT_TRUE(login.size() <= api::kPublicBodyMaxBytes);
  TEST_ASSERT_EQUAL_UINT16(204, rig.send(post("/api/login", login)).status);
}

void test_no_body_is_read_where_no_route_takes_one() {
  Rig rig;
  const std::string tok = rig.new_session();
  const Req cases[] = {
      get("/"),
      get("/assets/app.js"),
      get("/api/hello"),
      get("/api/state").session(tok),
      get("/some/spa/path"),
      post("/api/nope"),
      post("/api/state"),  // 405
      get("/api/%73tate"),
      post("/api/ota").session(tok).type("application/octet-stream"),
  };
  for (const Req& q : cases) {
    const Head h = admit(rig, q, "4096");
    TEST_ASSERT_TRUE_MESSAGE(h.a.verdict == Admit::NoBody, q.path.c_str());
  }
  // Nothing declared, nothing to wait for.
  for (const char* n : {"", "0"}) {
    TEST_ASSERT_TRUE(admit(rig, post("/api/login"), n).a.verdict ==
                     Admit::NoBody);
  }
}

// The glue passes no body to these: the declared one is never waited for.
void test_a_declared_but_unread_body_does_not_change_a_get() {
  Rig rig;
  Req hello = get("/api/hello");
  hello.clen = "4096";
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(hello).status);
  Req state = get("/api/state").session(rig.new_session());
  state.clen = "10";
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(state).status);
}

// A stream hands the socket away: left over body bytes have no reader.
void test_an_event_stream_request_with_a_body_is_refused() {
  Rig rig;
  const std::string tok = rig.new_session();
  Req q = get("/api/events").session(tok);
  expect_refused(admit(rig, q, "1"), 400, "format", "events with a body");
  TEST_ASSERT_TRUE(admit(rig, q, "0").a.verdict == Admit::NoBody);
  q.clen = "5";
  const Reply a = rig.send(q);
  TEST_ASSERT_TRUE(a.out.action == api::Action::Respond);
  TEST_ASSERT_EQUAL_UINT16(400, a.status);
}

void test_bad_body_headers_are_refused_before_the_body() {
  Rig rig;
  const std::string tok = rig.new_session();
  const Req hvac = post("/api/hvac").session(tok);
  expect_refused(admit(rig, hvac, "abc"), 400, "format", "bad length");
  expect_refused(admit(rig, post("/api/hvac").session(tok).type("text/plain")),
                 400, "json", "content type");
  expect_refused(admit(rig, post("/api/login").type("")), 400, "json",
                 "login content type");
  expect_refused(admit(rig, post("/api/ota").session(tok).type("text/plain")),
                 400, "format", "ota content type");
}

void test_a_locked_out_source_is_refused_before_its_body() {
  Rig rig;
  const std::string tok = rig.new_session();
  for (int i = 0; i < 5; ++i) {
    rig.send(post("/api/login", "{\"password\":\"wrong one\"}"));
  }
  const Head login = admit(rig, post("/api/login"));
  expect_refused(login, 429, "locked", "login");
  TEST_ASSERT_EQUAL_UINT32(5, login.retry_after);
  expect_refused(admit(rig, put("/api/auth/password").session(tok)), 429,
                 "locked", "password change");
  TEST_ASSERT_TRUE(admit(rig, post("/api/login").from("10.0.0.9")).a.verdict ==
                   Admit::ReadBody);
  // Other routes do not care.
  TEST_ASSERT_TRUE(admit(rig, put("/api/debug").session(tok)).a.verdict ==
                   Admit::ReadBody);
}

void test_a_used_up_setup_limit_is_refused_before_the_body() {
  Rig rig;
  rig.setup.active = true;
  const Req setup = post("/api/setup").ap();
  for (int i = 0; i < 20; ++i) {  // looking does not count
    TEST_ASSERT_TRUE(admit(rig, setup).a.verdict == Admit::ReadBody);
  }
  for (int i = 0; i < 5; ++i) rig.send(post("/api/setup", "{}").ap());
  rig.clock.advance_us(5 * kSec);
  const size_t lines = rig.log.entries.size();
  const Head h = admit(rig, setup);
  expect_refused(h, 429, "locked", "setup");
  TEST_ASSERT_EQUAL_UINT32(55, h.retry_after);
  TEST_ASSERT_EQUAL_UINT(lines + 1, rig.log.entries.size());
  EQ_STR("setup refused: locked from 192.168.4.2", rig.log.entries.back().text);
}

void test_admission_has_no_effect_of_its_own() {
  Rig rig;
  rig.setup.active = true;
  const std::string tok = rig.new_session();
  for (const BodyRoute& r : kSessionBodies) admit(rig, req_of(r).session(tok));
  admit(rig, post("/api/setup").ap());
  admit(rig, post("/api/login"));
  TEST_ASSERT_TRUE(rig.untouched());
}

}  // namespace

void run_admission_tests() {
  RUN_TEST(test_unauthorised_requests_are_refused_from_the_head_alone);
  RUN_TEST(test_public_body_routes_get_a_short_deadline);
  RUN_TEST(test_public_body_routes_have_a_small_cap);
  RUN_TEST(test_the_largest_login_and_setup_requests_fit_the_cap);
  RUN_TEST(test_no_body_is_read_where_no_route_takes_one);
  RUN_TEST(test_a_declared_but_unread_body_does_not_change_a_get);
  RUN_TEST(test_an_event_stream_request_with_a_body_is_refused);
  RUN_TEST(test_bad_body_headers_are_refused_before_the_body);
  RUN_TEST(test_a_locked_out_source_is_refused_before_its_body);
  RUN_TEST(test_a_used_up_setup_limit_is_refused_before_the_body);
  RUN_TEST(test_admission_has_no_effect_of_its_own);
}
