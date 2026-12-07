#include <unity.h>

#include <string>
#include <vector>

#include "api_rig.hpp"
#include "api_suites.hpp"

using namespace apitest;

namespace {

// An oracle written from docs/spec/rest-api.md and security.md only: it
// shares no code with the router or with auth::authorize().
enum Cls { kNone, kSession, kSetup };
constexpr unsigned G = 1, P = 2, U = 4;

struct RouteSpec {
  const char* path;
  unsigned methods;  // bit set of G, P, U
  Cls cls;
  const char* valid_body;  // would take effect if it were let through
  bool stream;
};

const RouteSpec kRoutes[] = {
    {"/", G, kNone, "", false},
    {"/assets/app.js", G, kNone, "", false},
    {"/api/hello", G, kNone, "", false},
    {"/api/login", P, kNone, "{\"password\":\"correct horse\"}", false},
    {"/api/logout", P, kSession, "", false},
    {"/api/state", G, kSession, "", false},
    {"/api/events", G, kSession, "", false},
    {"/api/hvac", P, kSession, "{\"power\":\"on\"}", false},
    {"/api/hvac/remote_temp", P, kSession, "{\"temp\":21.5}", false},
    {"/api/config/net", G | U, kSession, "{\"ssid\":\"x\"}", false},
    {"/api/config/mqtt", G | U, kSession, "{\"host\":\"h\"}", false},
    {"/api/config/unit", G | U, kSession, "{\"min_c\":20}", false},
    {"/api/config/env", G | U, kSession, "{\"altitude_m\":5}", false},
    {"/api/auth/password", U, kSession,
     "{\"current\":\"correct horse\",\"new\":\"another secret\"}", false},
    {"/api/wifi/scan", G, kSetup, "", false},
    {"/api/setup", P, kSetup, "{\"ssid\":\"x\",\"psk\":\"abcdefgh\"}", false},
    {"/api/log", G, kSession, "", false},
    {"/api/debug", U, kSession, "{\"packets\":true}", false},
    {"/api/ota", P, kSession, "", true},
    {"/api/reboot", P, kSession, "", false},
    {"/api/factory-reset", P, kSession, "{\"confirm\":\"reset\"}", false},
};

struct Expect {
  uint16_t status;  // 0 = let through the gate
  const char* code;
};

Expect oracle(const RouteSpec& r, api::Method m, bool session, bool ap,
              bool setup, bool xe4m) {
  unsigned bit = 0;
  if (m == api::Method::Get) bit = G;
  if (m == api::Method::Post) bit = P;
  if (m == api::Method::Put) bit = U;
  if ((r.methods & bit) == 0) return {405, "method"};
  if (r.cls == kSession && !session) return {401, "auth"};
  if (r.cls == kSetup && !(setup && ap)) return {403, "forbidden"};
  if (m != api::Method::Get && !xe4m) return {403, "csrf"};
  return {0, ""};
}

const api::Method kMethods[] = {api::Method::Get,    api::Method::Post,
                                api::Method::Put,    api::Method::Delete,
                                api::Method::Head,   api::Method::Other};

Req build(Rig& rig, const RouteSpec& r, api::Method m, bool session, bool ap,
          bool xe4m, const std::string& body) {
  Req q = make(m, r.path, body);
  if (r.stream && m != api::Method::Get) {
    q.ctype = "application/octet-stream";
    q.clen = "4096";
  }
  if (!xe4m) q.no_csrf();
  if (ap) q.ap();
  if (session) q.session(rig.new_session());
  return q;
}

bool is_gate_denial(const Reply& a) {
  return a.out.action == api::Action::Respond &&
         (a.status == 401 || a.status == 403 || a.status == 405);
}

void test_route_method_auth_table_against_the_oracle() {
  unsigned cases = 0;
  for (const RouteSpec& r : kRoutes) {
    for (api::Method m : kMethods) {
      for (int session = 0; session < 2; ++session) {
        for (int ap = 0; ap < 2; ++ap) {
          for (int setup = 0; setup < 2; ++setup) {
            for (int xe = 0; xe < 2; ++xe) {
              Rig rig;
              rig.setup.active = setup;
              const Req q = build(rig, r, m, session, ap, xe, "{}");
              rig.sessions_base = rig.sessions.size();
              const Reply a = rig.send(q);
              const Expect e = oracle(r, m, session, ap, setup, xe);
              const std::string what =
                  std::string(r.path) + " m" + std::to_string(int(m)) +
                  " s" + std::to_string(session) + " ap" + std::to_string(ap) +
                  " setup" + std::to_string(setup) + " x" + std::to_string(xe);
              ++cases;
              if (e.status != 0) {
                TEST_ASSERT_TRUE_MESSAGE(a.out.action == api::Action::Respond,
                                         what.c_str());
                TEST_ASSERT_EQUAL_UINT16_MESSAGE(e.status, a.status, what.c_str());
                TEST_ASSERT_EQUAL_STRING_MESSAGE(e.code, a.err().c_str(),
                                                 what.c_str());
                // A denied request has no side effect at all.
                TEST_ASSERT_TRUE_MESSAGE(rig.untouched(), what.c_str());
              } else {
                TEST_ASSERT_FALSE_MESSAGE(is_gate_denial(a), what.c_str());
              }
            }
          }
        }
      }
    }
  }
  TEST_ASSERT_EQUAL_UINT(21u * 6 * 16, cases);
}

// The same table decided from the head only: a denial never reads the body,
// and nothing else is turned away.
void test_admission_agrees_with_the_oracle() {
  for (const RouteSpec& r : kRoutes) {
    for (api::Method m : kMethods) {
      for (int bits = 0; bits < 16; ++bits) {
        const bool session = bits & 1, ap = bits & 2, setup = bits & 4,
                   xe = bits & 8;
        Rig rig;
        rig.setup.active = setup;
        Req q = build(rig, r, m, session, ap, xe, "{}");
        q.body.clear();  // not read yet; "2" stays declared
        api::Response resp;
        const api::Admission a = rig.api.admit(q.view(), resp);
        const Expect e = oracle(r, m, session, ap, setup, xe);
        const std::string what = std::string(r.path) + " m" +
                                 std::to_string(int(m)) + " b" +
                                 std::to_string(bits);
        if (e.status == 401 || e.status == 403) {
          TEST_ASSERT_TRUE_MESSAGE(a.verdict == api::Admit::Refused,
                                   what.c_str());
          TEST_ASSERT_EQUAL_UINT16_MESSAGE(e.status, resp.status, what.c_str());
        } else if (e.status != 0) {  // 404/405: handle() answers, unread
          TEST_ASSERT_TRUE_MESSAGE(a.verdict == api::Admit::NoBody,
                                   what.c_str());
        } else {
          TEST_ASSERT_FALSE_MESSAGE(resp.status == 401 || resp.status == 403,
                                    what.c_str());
        }
      }
    }
  }
}

// docs/issues.md W-01/W-02/W-03: the legacy firmware answered 401 and then
// ran the handler anyway. Here every state changing route, called without
// credentials in every way that matters, must change nothing.
void test_legacy_auth_bypass_regression_no_side_effects() {
  unsigned checked = 0;
  for (const RouteSpec& r : kRoutes) {
    if (!(r.methods & (P | U))) continue;
    const api::Method m = (r.methods & P) ? api::Method::Post : api::Method::Put;
    for (int ap = 0; ap < 2; ++ap) {
      for (int setup = 0; setup < 2; ++setup) {
        for (int xe = 0; xe < 2; ++xe) {
          const bool open_by_design =
              (r.cls == kNone && xe) || (r.cls == kSetup && setup && ap && xe);
          if (open_by_design) continue;
          Rig rig;
          rig.setup.active = setup;
          const Reply a = rig.send(build(rig, r, m, false, ap, xe, r.valid_body));
          const std::string what = std::string(r.path) + " ap" + std::to_string(ap) +
                                   " setup" + std::to_string(setup) + " x" +
                                   std::to_string(xe);
          TEST_ASSERT_TRUE_MESSAGE(a.status == 401 || a.status == 403, what.c_str());
          TEST_ASSERT_TRUE_MESSAGE(a.out.action == api::Action::Respond, what.c_str());
          TEST_ASSERT_TRUE_MESSAGE(rig.untouched(), what.c_str());
          TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.commands.total(), what.c_str());
          TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.system.calls(), what.c_str());
          TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.ota_writer.begin_calls, what.c_str());
          TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.crypto.pbkdf2_calls, what.c_str());
          ++checked;
        }
      }
    }
  }
  TEST_ASSERT_TRUE(checked > 60);
}

void test_session_without_csrf_header_changes_nothing() {
  for (const RouteSpec& r : kRoutes) {
    if (!(r.methods & (P | U)) || r.cls == kNone) continue;
    const api::Method m = (r.methods & P) ? api::Method::Post : api::Method::Put;
    Rig rig;
    rig.setup.active = true;  // even with a setup window open on the AP
    Req q = build(rig, r, m, true, true, false, r.valid_body);
    rig.sessions_base = rig.sessions.size();
    const Reply a = rig.send(q);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(403, a.status, r.path);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("csrf", a.err().c_str(), r.path);
    TEST_ASSERT_TRUE_MESSAGE(rig.untouched(), r.path);
  }
}

void test_login_without_csrf_header_is_refused() {
  Rig rig;
  const Reply a = rig.send(post("/api/login", "{\"password\":\"correct horse\"}").no_csrf());
  TEST_ASSERT_EQUAL_UINT16(403, a.status);
  TEST_ASSERT_TRUE(rig.untouched());
  TEST_ASSERT_EQUAL_INT(0, rig.crypto.pbkdf2_calls);
}

void test_forged_credentials_open_nothing() {
  for (const RouteSpec& r : kRoutes) {
    if (r.cls != kSession) continue;
    const api::Method m = (r.methods & P)   ? api::Method::Post
                          : (r.methods & U) ? api::Method::Put
                                            : api::Method::Get;
    for (const char* cookie :
         {"sid=00000000000000000000000000000000", "sid=ffffffffffffffffffffffffffffffff",
          "sid=", "admin=1", "Authorization: Basic YWRtaW46", "session=1",
          "sid=0123456789abcdef0123456789abcdef"}) {
      Rig rig;
      Req q = build(rig, r, m, false, false, true, r.valid_body);
      q.cookie = cookie;
      const Reply a = rig.send(q);
      TEST_ASSERT_EQUAL_UINT16_MESSAGE(401, a.status, r.path);
      TEST_ASSERT_TRUE_MESSAGE(rig.untouched(), r.path);
    }
  }
}

void test_a_session_does_not_open_setup_routes_and_setup_does_not_open_session_routes() {
  for (const RouteSpec& r : kRoutes) {
    if (r.cls == kNone) continue;
    const api::Method m = (r.methods & P)   ? api::Method::Post
                          : (r.methods & U) ? api::Method::Put
                                            : api::Method::Get;
    Rig rig;
    rig.setup.active = true;
    if (r.cls == kSetup) {
      // Session, but on the STA side: closed.
      Req q = build(rig, r, m, true, false, true, r.valid_body);
      TEST_ASSERT_EQUAL_UINT16_MESSAGE(403, rig.send(q).status, r.path);
    } else {
      // Setup window on the AP without a session: closed.
      Req q = build(rig, r, m, false, true, true, r.valid_body);
      TEST_ASSERT_EQUAL_UINT16_MESSAGE(401, rig.send(q).status, r.path);
    }
  }
}

void test_setup_window_closing_closes_the_routes_at_once() {
  Rig rig;
  rig.setup.active = true;
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/wifi/scan").ap()).status);
  rig.setup.active = false;
  TEST_ASSERT_EQUAL_UINT16(403, rig.send(get("/api/wifi/scan").ap()).status);
  rig.setup.active = true;
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/wifi/scan").ap()).status);
}

void test_open_routes_work_for_everyone() {
  for (int ap = 0; ap < 2; ++ap) {
    for (int setup = 0; setup < 2; ++setup) {
      Rig rig;
      rig.setup.active = setup;
      Req h = get("/api/hello");
      if (ap) h.ap();
      TEST_ASSERT_EQUAL_UINT16(200, rig.send(h).status);
      Req a = get("/assets/app.js");
      if (ap) a.ap();
      TEST_ASSERT_TRUE(rig.send(a).out.action == api::Action::Asset);
    }
  }
}

void test_every_route_answers_every_request_with_full_privileges() {
  // Even with a session and an open setup window: whatever the body, a
  // reply or an action comes back, never silence.
  const char* bodies[] = {"",           "{}",         "[]",        "null",
                          "{\"a\":1}",  "x",          "{\"",       "\xff\xfe",
                          "{\"password\":1,\"ssid\":[],\"temp\":{}}"};
  for (const RouteSpec& r : kRoutes) {
    for (api::Method m : kMethods) {
      for (const char* b : bodies) {
        Rig rig;
        rig.setup.active = true;
        Req q = build(rig, r, m, true, true, true, b);
        q.clen = std::to_string(q.body.size());
        if (r.stream && m != api::Method::Get) q.clen = "4096";
        api::Response resp;
        const api::Outcome o = rig.api.handle(q.view(), resp);
        if (o.action == api::Action::Respond) {
          TEST_ASSERT_TRUE_MESSAGE(resp.status != 0, r.path);
        } else {
          TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, resp.status, r.path);
        }
      }
    }
  }
}

}  // namespace

void run_matrix_tests() {
  RUN_TEST(test_route_method_auth_table_against_the_oracle);
  RUN_TEST(test_admission_agrees_with_the_oracle);
  RUN_TEST(test_legacy_auth_bypass_regression_no_side_effects);
  RUN_TEST(test_session_without_csrf_header_changes_nothing);
  RUN_TEST(test_login_without_csrf_header_is_refused);
  RUN_TEST(test_forged_credentials_open_nothing);
  RUN_TEST(test_a_session_does_not_open_setup_routes_and_setup_does_not_open_session_routes);
  RUN_TEST(test_setup_window_closing_closes_the_routes_at_once);
  RUN_TEST(test_open_routes_work_for_everyone);
  RUN_TEST(test_every_route_answers_every_request_with_full_privileges);
}
