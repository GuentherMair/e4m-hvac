#include <unity.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "e4m/auth/authorize.hpp"
#include "e4m/auth/ports.hpp"

using namespace e4m::auth;

namespace {

// Oracle outcomes, spelled independently of Verdict.
enum class Out : uint8_t { Allow, Err401Auth, Err403Csrf, Err403Forbidden };

// One row per (class, session_valid, setup_active, iface): 3*2*2*2 = 24.
// Columns: GET/HEAD | mutating method with X-E4M | mutating without X-E4M.
struct Row {
  AuthClass cls;
  bool session;
  bool setup;
  Interface iface;
  Out safe;
  Out mut_hdr;
  Out mut_nohdr;
};

constexpr Out A = Out::Allow;
constexpr Out U = Out::Err401Auth;
constexpr Out C = Out::Err403Csrf;
constexpr Out F = Out::Err403Forbidden;
constexpr AuthClass kNone = AuthClass::None;
constexpr AuthClass kSess = AuthClass::Session;
constexpr AuthClass kSetup = AuthClass::Setup;
constexpr AuthClass kRead = AuthClass::Read;
constexpr Interface kSta = Interface::Sta;
constexpr Interface kAp = Interface::Ap;

const Row kOracle[] = {
    // None: open to everyone, only the CSRF header matters.
    {kNone, false, false, kSta, A, A, C},
    {kNone, false, false, kAp, A, A, C},
    {kNone, false, true, kSta, A, A, C},
    {kNone, false, true, kAp, A, A, C},
    {kNone, true, false, kSta, A, A, C},
    {kNone, true, false, kAp, A, A, C},
    {kNone, true, true, kSta, A, A, C},
    {kNone, true, true, kAp, A, A, C},
    // Session: no session -> 401 whatever else is true (setup mode and the
    // AP interface give no shortcut); with a session the CSRF rule applies.
    {kSess, false, false, kSta, U, U, U},
    {kSess, false, false, kAp, U, U, U},
    {kSess, false, true, kSta, U, U, U},
    {kSess, false, true, kAp, U, U, U},
    {kSess, true, false, kSta, A, A, C},
    {kSess, true, false, kAp, A, A, C},
    {kSess, true, true, kSta, A, A, C},
    {kSess, true, true, kAp, A, A, C},
    // Setup: only the setup window on the AP; a session never substitutes.
    {kSetup, false, false, kSta, F, F, F},
    {kSetup, false, false, kAp, F, F, F},
    {kSetup, false, true, kSta, F, F, F},
    {kSetup, false, true, kAp, A, A, C},
    {kSetup, true, false, kSta, F, F, F},
    {kSetup, true, false, kAp, F, F, F},
    {kSetup, true, true, kSta, F, F, F},
    {kSetup, true, true, kAp, A, A, C},
};

struct Expect {
  bool allowed;
  uint16_t status;
  const char* code;
};

Expect expect_of(Out o) {
  switch (o) {
    case Out::Allow: return {true, 0, ""};
    case Out::Err401Auth: return {false, 401, "auth"};
    case Out::Err403Csrf: return {false, 403, "csrf"};
    case Out::Err403Forbidden: return {false, 403, "forbidden"};
  }
  return {false, 0, "?"};
}

const Method kMethods[] = {Method::Get,  Method::Head,   Method::Post,
                           Method::Put,  Method::Delete, Method::Other};

bool is_safe(Method m) { return m == Method::Get || m == Method::Head; }

const Row* find_row(AuthClass c, bool session, bool setup, Interface i) {
  const Row* hit = nullptr;
  for (const Row& r : kOracle) {
    if (r.cls == c && r.session == session && r.setup == setup &&
        r.iface == i) {
      TEST_ASSERT_NULL_MESSAGE(hit, "oracle row defined twice");
      hit = &r;
    }
  }
  return hit;
}

void check(const Request& req, Out want, const char* what) {
  const Decision d = authorize(req);
  const Expect e = expect_of(want);
  TEST_ASSERT_EQUAL_MESSAGE(e.allowed, d.allowed(), what);
  TEST_ASSERT_EQUAL_MESSAGE(e.status, d.status(), what);
  TEST_ASSERT_EQUAL_STRING_MESSAGE(e.code, std::string(d.code()).c_str(), what);
}

void test_full_cartesian_product_matches_oracle() {
  int cases = 0;
  for (AuthClass cls : {kNone, kSess, kSetup}) {
    for (Method m : kMethods) {
      for (bool hdr : {false, true}) {
        for (bool session : {false, true}) {
          for (bool setup : {false, true}) {
            for (Interface iface : {kSta, kAp}) {
              const Row* row = find_row(cls, session, setup, iface);
              TEST_ASSERT_NOT_NULL_MESSAGE(row, "oracle row missing");
              const Out want =
                  is_safe(m) ? row->safe
                             : (hdr ? row->mut_hdr : row->mut_nohdr);
              Request r;
              r.route_class = cls;
              r.method = m;
              r.has_x_e4m_header = hdr;
              r.session_valid = session;
              r.setup_mode_active = setup;
              r.iface = iface;
              check(r, want, "cartesian");
              ++cases;
            }
          }
        }
      }
    }
  }
  TEST_ASSERT_EQUAL_INT(3 * 6 * 2 * 2 * 2 * 2, cases);
  TEST_ASSERT_EQUAL_UINT32(24, sizeof kOracle / sizeof kOracle[0]);
}

// Legacy W-01/H-01: a failed check must never fall through to "allowed".
void test_session_route_without_session_is_never_allowed() {
  for (Method m : kMethods) {
    for (bool hdr : {false, true}) {
      for (bool setup : {false, true}) {
        for (Interface iface : {kSta, kAp}) {
          Request r;
          r.route_class = kSess;
          r.method = m;
          r.has_x_e4m_header = hdr;
          r.session_valid = false;
          r.setup_mode_active = setup;
          r.iface = iface;
          const Decision d = authorize(r);
          TEST_ASSERT_FALSE(d.allowed());
          TEST_ASSERT_EQUAL_UINT16(401, d.status());
        }
      }
    }
  }
}

void test_default_constructed_values_deny() {
  TEST_ASSERT_FALSE(Decision{}.allowed());
  TEST_ASSERT_EQUAL_UINT16(401, Decision{}.status());
  const Decision d = authorize(Request{});
  TEST_ASSERT_FALSE(d.allowed());
  TEST_ASSERT_EQUAL_UINT16(401, d.status());
}

// Corrupted enum values (memory damage, a new route class forgotten here)
// fail closed or behave like the strictest known value.
void test_out_of_range_enums_fail_closed() {
  for (int v = 4; v < 256; ++v) {
    Request r;
    r.route_class = static_cast<AuthClass>(v);
    r.method = Method::Get;
    r.has_x_e4m_header = true;
    r.session_valid = true;
    r.setup_mode_active = true;
    r.iface = kAp;
    const Decision d = authorize(r);
    TEST_ASSERT_FALSE(d.allowed());
    TEST_ASSERT_EQUAL_UINT16(403, d.status());
  }
  for (int v = 6; v < 256; ++v) {
    Request r;
    r.route_class = kSess;
    r.method = static_cast<Method>(v);
    r.session_valid = true;
    r.has_x_e4m_header = false;
    TEST_ASSERT_EQUAL_STRING("csrf", std::string(authorize(r).code()).c_str());
    r.has_x_e4m_header = true;
    TEST_ASSERT_TRUE(authorize(r).allowed());
  }
  for (int v = 2; v < 256; ++v) {
    Request r;
    r.route_class = kSetup;
    r.method = Method::Get;
    r.setup_mode_active = true;
    r.iface = static_cast<Interface>(v);
    TEST_ASSERT_FALSE(authorize(r).allowed());
  }
}

struct Route {
  Method method;
  const char* path;
  AuthClass cls;
};

// Classes of the routes in docs/spec/rest-api.md (anything not listed is
// "none": assets, hello, login).
const Route kRoutes[] = {
    {Method::Get, "/", kNone},
    {Method::Get, "/assets/app.js", kNone},
    {Method::Get, "/api/hello", kNone},
    {Method::Post, "/api/login", kNone},
    {Method::Post, "/api/logout", kSess},
    {Method::Get, "/api/state", kRead},
    {Method::Get, "/api/events", kSess},
    {Method::Post, "/api/hvac", kSess},
    {Method::Post, "/api/hvac/remote_temp", kSess},
    {Method::Get, "/api/config/net", kSess},
    {Method::Put, "/api/config/mqtt", kSess},
    {Method::Put, "/api/auth/password", kSess},
    {Method::Get, "/api/wifi/scan", kSetup},
    {Method::Post, "/api/setup", kSetup},
    {Method::Get, "/api/log", kSess},
    {Method::Put, "/api/debug", kSess},
    {Method::Post, "/api/ota", kSess},
    {Method::Post, "/api/reboot", kSess},
    {Method::Post, "/api/factory-reset", kSess},
};

// Legacy W-02/W-03/W-38: reset, reboot and OTA need session AND header.
void test_state_changing_routes_need_session_and_header() {
  for (const Route& rt : kRoutes) {
    const bool mutating = !is_safe(rt.method);
    Request r;
    r.route_class = rt.cls;
    r.method = rt.method;
    r.setup_mode_active = false;
    r.iface = kSta;

    // Anonymous.
    r.session_valid = false;
    r.has_x_e4m_header = true;
    const Decision anon = authorize(r);
    TEST_ASSERT_EQUAL_MESSAGE(rt.cls == kNone, anon.allowed(), rt.path);

    // Session on STA.
    r.session_valid = true;
    r.has_x_e4m_header = false;
    const Decision no_hdr = authorize(r);
    const bool expect_ok_no_hdr = rt.cls == kNone ? !mutating
                                  : rt.cls == kSess || rt.cls == kRead
                                      ? !mutating
                                      : false;
    TEST_ASSERT_EQUAL_MESSAGE(expect_ok_no_hdr, no_hdr.allowed(), rt.path);
    if (mutating && rt.cls == kSess) {
      TEST_ASSERT_EQUAL_STRING_MESSAGE(
          "csrf", std::string(no_hdr.code()).c_str(), rt.path);
    }
    r.has_x_e4m_header = true;
    TEST_ASSERT_EQUAL_MESSAGE(rt.cls != kSetup, authorize(r).allowed(),
                              rt.path);
  }
}

// Read: a session as for Session; without one, GET/HEAD only, and only when
// the owner allows it and the request came in on the station side.
void test_read_routes_open_only_for_safe_station_requests_when_enabled() {
  struct ReadRow {
    bool session;
    bool open;
    Interface iface;
    Out safe;
    Out mut_hdr;
    Out mut_nohdr;
  };
  const ReadRow rows[] = {
      {false, false, kSta, U, U, U}, {false, false, kAp, U, U, U},
      {false, true, kSta, A, U, U},  {false, true, kAp, U, U, U},
      {true, false, kSta, A, A, C},  {true, false, kAp, A, A, C},
      {true, true, kSta, A, A, C},   {true, true, kAp, A, A, C},
  };
  int cases = 0;
  for (const ReadRow& row : rows) {
    for (Method m : kMethods) {
      for (bool hdr : {false, true}) {
        for (bool setup : {false, true}) {
          Request r;
          r.route_class = kRead;
          r.method = m;
          r.has_x_e4m_header = hdr;
          r.session_valid = row.session;
          r.open_read = row.open;
          r.setup_mode_active = setup;
          r.iface = row.iface;
          check(r, is_safe(m) ? row.safe : (hdr ? row.mut_hdr : row.mut_nohdr),
                "read");
          ++cases;
        }
      }
    }
  }
  TEST_ASSERT_EQUAL_INT(8 * 6 * 2 * 2, cases);
}

// The switch concerns Read routes only.
void test_open_read_does_not_open_any_other_class() {
  for (AuthClass cls : {kNone, kSess, kSetup}) {
    for (Method m : kMethods) {
      for (bool session : {false, true}) {
        for (bool setup : {false, true}) {
          for (Interface iface : {kSta, kAp}) {
            Request off;
            off.route_class = cls;
            off.method = m;
            off.has_x_e4m_header = true;
            off.session_valid = session;
            off.setup_mode_active = setup;
            off.iface = iface;
            Request on = off;
            on.open_read = true;
            TEST_ASSERT_EQUAL(authorize(off).verdict, authorize(on).verdict);
          }
        }
      }
    }
  }
}

void test_setup_routes_only_in_open_setup_window_on_ap() {
  for (const Route& rt : kRoutes) {
    if (rt.cls != kSetup) continue;
    Request r;
    r.route_class = kSetup;
    r.method = rt.method;
    r.has_x_e4m_header = true;
    r.session_valid = false;

    r.setup_mode_active = true;
    r.iface = kAp;
    TEST_ASSERT_TRUE_MESSAGE(authorize(r).allowed(), rt.path);
    r.iface = kSta;  // setup active but request came over the LAN
    TEST_ASSERT_FALSE_MESSAGE(authorize(r).allowed(), rt.path);
    r.setup_mode_active = false;  // window closed: closes immediately
    r.iface = kAp;
    const Decision closed = authorize(r);
    TEST_ASSERT_FALSE_MESSAGE(closed.allowed(), rt.path);
    TEST_ASSERT_EQUAL_UINT16(403, closed.status());
    TEST_ASSERT_EQUAL_STRING("forbidden", std::string(closed.code()).c_str());
  }
}

}  // namespace

void run_authorize_tests() {
  RUN_TEST(test_full_cartesian_product_matches_oracle);
  RUN_TEST(test_session_route_without_session_is_never_allowed);
  RUN_TEST(test_default_constructed_values_deny);
  RUN_TEST(test_out_of_range_enums_fail_closed);
  RUN_TEST(test_state_changing_routes_need_session_and_header);
  RUN_TEST(test_read_routes_open_only_for_safe_station_requests_when_enabled);
  RUN_TEST(test_open_read_does_not_open_any_other_class);
  RUN_TEST(test_setup_routes_only_in_open_setup_window_on_ap);
}
