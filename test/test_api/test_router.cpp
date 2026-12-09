#include <unity.h>

#include <string>
#include <vector>

#include "api_rig.hpp"
#include "api_suites.hpp"
#include "e4m/api/json_util.hpp"

using namespace apitest;
using e4m::api::Action;
using e4m::api::Err;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

void test_unknown_api_paths_are_404_json() {
  Rig rig;
  const char* paths[] = {"/api",         "/api/",       "/api/nope",
                         "/api/state/",  "/api/STATE",  "/api/%73tate",
                         "/api/../state", "/api//state", "/api/config",
                         "/api/config/auth", "/api/config/net/x"};
  for (const char* p : paths) {
    for (bool authed : {false, true}) {
      Req r = get(p);
      if (authed) r.session(rig.new_session());
      const Reply a = rig.send(r);
      TEST_ASSERT_EQUAL_UINT16_MESSAGE(404, a.status, p);
      TEST_ASSERT_TRUE_MESSAGE(a.out.action == Action::Respond, p);
      EQ_STR("not_found", a.err());
    }
  }
  TEST_ASSERT_TRUE(rig.untouched());
}

void test_unknown_api_path_in_setup_ap_is_not_redirected() {
  Rig rig;
  rig.setup.active = true;
  const Reply a = rig.send(get("/api/nope").ap());
  TEST_ASSERT_EQUAL_UINT16(404, a.status);
  TEST_ASSERT_TRUE(a.location.empty());
}

void test_wrong_method_is_405_with_allow() {
  struct C {
    const char* path;
    api::Method m;
    const char* allow;
  };
  const C cases[] = {
      {"/api/hello", api::Method::Post, "GET"},
      {"/api/hello", api::Method::Put, "GET"},
      {"/api/login", api::Method::Get, "POST"},
      {"/api/state", api::Method::Post, "GET"},
      {"/api/config/net", api::Method::Post, "GET, PUT"},
      {"/api/config/mqtt", api::Method::Delete, "GET, PUT"},
      {"/api/reboot", api::Method::Get, "POST"},
      {"/api/factory-reset", api::Method::Get, "POST"},
      {"/api/ota", api::Method::Put, "POST"},
      {"/api/debug", api::Method::Post, "PUT"},
      {"/api/auth/password", api::Method::Post, "PUT"},
      {"/api/events", api::Method::Post, "GET"},
      {"/", api::Method::Post, "GET"},
      {"/assets/app.js", api::Method::Put, "GET"},
      {"/api/state", api::Method::Head, "GET"},
      {"/api/state", api::Method::Other, "GET"},
      {"/api/hvac", api::Method::Get, "POST"},
  };
  for (const C& c : cases) {
    Rig rig;
    Req r = make(c.m, c.path, "");
    r.session(rig.new_session());
    const Reply a = rig.send(r);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(405, a.status, c.path);
    EQ_STR(c.allow, a.allow);
    EQ_STR("method", a.err());
    TEST_ASSERT_TRUE(rig.untouched());
  }
}

void test_405_does_not_need_a_session() {
  Rig rig;
  // GET on a state changing route never reaches any handler.
  for (const char* p : {"/api/reboot", "/api/factory-reset", "/api/ota",
                        "/api/logout", "/api/setup"}) {
    const Reply a = rig.send(get(p));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(405, a.status, p);
  }
  TEST_ASSERT_TRUE(rig.untouched());
}

void test_assets_are_reported_to_the_glue() {
  Rig rig;
  Reply a = rig.send(get("/"));
  TEST_ASSERT_TRUE(a.out.action == Action::Asset);
  EQ_STR("/", a.asset_path);
  TEST_ASSERT_FALSE(a.out.asset.spa_fallback);
  TEST_ASSERT_EQUAL_UINT16(0, a.status);

  a = rig.send(get("/assets/app.js"));
  TEST_ASSERT_TRUE(a.out.action == Action::Asset);
  TEST_ASSERT_FALSE(a.out.asset.spa_fallback);

  a = rig.send(get("/assets/sub/dir/x.css"));
  TEST_ASSERT_TRUE(a.out.action == Action::Asset);

  // The same from the setup AP.
  rig.setup.active = true;
  a = rig.send(get("/").ap());
  TEST_ASSERT_TRUE(a.out.action == Action::Asset);
  a = rig.send(get("/assets/app.css").ap());
  TEST_ASSERT_TRUE(a.out.action == Action::Asset);
}

void test_asset_traversal_never_reaches_the_glue() {
  Rig rig;
  const char* bad[] = {"/assets/../api/state", "/assets/%2e%2e/x",
                       "/assets/..", "/assets/./x", "/assets//x",
                       "/assets/a\\b", "/assets/a%00b"};
  for (const char* p : bad) {
    const Reply a = rig.send(get(p));
    TEST_ASSERT_TRUE_MESSAGE(a.out.action == Action::Respond, p);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(404, a.status, p);
  }
  // A NUL inside the path.
  Req r = get(std::string("/assets/a\0b", 11));
  TEST_ASSERT_EQUAL_UINT16(404, rig.send(r).status);
  // Overlong path.
  TEST_ASSERT_EQUAL_UINT16(
      404, rig.send(get("/assets/" + std::string(300, 'a'))).status);
}

void test_spa_fallback_for_unknown_get_on_sta() {
  Rig rig;
  const char* paths[] = {"/settings", "/setup/wifi", "/generate_204",
                         "/hotspot-detect.html", "/index.html", "/favicon.ico",
                         "/assets/", "/API/state"};
  for (const char* p : paths) {
    const Reply a = rig.send(get(p));
    TEST_ASSERT_TRUE_MESSAGE(a.out.action == Action::Asset, p);
    TEST_ASSERT_TRUE_MESSAGE(a.out.asset.spa_fallback, p);
    TEST_ASSERT_TRUE_MESSAGE(a.location.empty(), p);
  }
}

void test_non_get_unknown_non_api_is_404() {
  Rig rig;
  for (auto m : {api::Method::Post, api::Method::Put, api::Method::Delete,
                 api::Method::Head, api::Method::Other}) {
    const Reply a = rig.send(make(m, "/whatever", ""));
    TEST_ASSERT_EQUAL_UINT16(404, a.status);
    EQ_STR("not_found", a.err());
  }
}

void test_captive_redirect_only_on_the_ap() {
  const char* probes[] = {"/generate_204", "/gen_204", "/hotspot-detect.html",
                          "/library/test/success.html", "/connecttest.txt",
                          "/ncsi.txt", "/redirect", "/canonical.html",
                          "/success.txt"};
  for (bool setup : {true, false}) {
    for (const char* p : probes) {
      Rig rig;
      rig.setup.active = setup;
      // AP: redirect, for GET and for other methods on probe URLs.
      for (auto m : {api::Method::Get, api::Method::Head, api::Method::Post}) {
        const Reply a = rig.send(make(m, p, "").ap());
        TEST_ASSERT_EQUAL_UINT16_MESSAGE(302, a.status, p);
        EQ_STR("http://192.168.4.1/", a.location);
        TEST_ASSERT_TRUE(a.out.action == Action::Respond);
        TEST_ASSERT_TRUE(a.body.empty());
        TEST_ASSERT_TRUE(a.cache == api::CacheControl::NoStore);
      }
      // STA: never redirected.
      const Reply s = rig.send(get(p));
      TEST_ASSERT_TRUE_MESSAGE(s.location.empty(), p);
      TEST_ASSERT_TRUE_MESSAGE(s.out.action == Action::Asset, p);
      TEST_ASSERT_TRUE(rig.untouched());
    }
  }
}

void test_captive_redirect_for_any_unknown_get_on_the_ap() {
  Rig rig;
  rig.setup.active = true;
  for (const char* p : {"/foo", "/some/deep/path", "/index.html", "/x.png",
                        "/a%20b", "/..", "/a//b"}) {
    const Reply a = rig.send(get(p).ap());
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(302, a.status, p);
    EQ_STR("http://192.168.4.1/", a.location);
  }
  // Non-probe, non-GET unknown path: nothing to redirect.
  TEST_ASSERT_EQUAL_UINT16(404, rig.send(post("/foo").ap()).status);
  // Known routes are untouched by the captive logic.
  TEST_ASSERT_TRUE(rig.send(get("/").ap()).out.action == Action::Asset);
  TEST_ASSERT_EQUAL_UINT16(200, rig.send(get("/api/hello").ap()).status);
}

void test_captive_redirect_does_not_need_setup_mode() {
  // The escalation AP has setup mode off but is still an AP client.
  Rig rig;
  rig.setup.active = false;
  EQ_STR("http://192.168.4.1/", rig.send(get("/generate_204").ap()).location);
}

void test_head_on_the_ap_follows_the_captive_rule() {
  Rig rig;
  const Reply a = rig.send(make(api::Method::Head, "/whatever", "").ap());
  TEST_ASSERT_EQUAL_UINT16(302, a.status);
  TEST_ASSERT_EQUAL_UINT16(404, rig.send(make(api::Method::Head, "/whatever", "")).status);
  TEST_ASSERT_EQUAL_UINT16(404, rig.send(make(api::Method::Head, "/api/x", "").ap()).status);
}

void test_event_stream_outcome_carries_the_session() {
  Rig rig;
  const std::string tok = rig.new_session();
  const Reply a = rig.send(get("/api/events").session(tok));
  TEST_ASSERT_TRUE(a.out.action == Action::EventStream);
  TEST_ASSERT_TRUE(a.out.session.has_value());
  EQ_STR(tok, std::string(a.out.session->view()));
  // Revoking it later is visible to the glue through the same table.
  rig.sessions.revoke(tok);
  TEST_ASSERT_FALSE(rig.sessions.validate(a.out.session->view(), rig.clock.now_us()));
}

// The documented table has no dead entries: all but `link`, which no
// route has a reason to use, are produced by a real request.
void test_every_error_code_is_reachable() {
  std::vector<std::string> seen;
  auto note = [&](const Reply& r) { seen.push_back(r.err()); };
  Rig rig;
  const std::string tok = rig.new_session();
  note(rig.send(post("/api/hvac", "{").session(tok)));                       // json
  note(rig.send(post("/api/hvac", "{}").session(tok)));                      // invalid
  note(rig.send(post("/api/hvac", "{\"setpoint\":99}").session(tok)));      // range
  note(rig.send(put("/api/config/net", "{\"psk\":\"x\"}").session(tok)));   // length
  note(rig.send(put("/api/config/net", "{\"hostname\":\"-\"}").session(tok)));  // format
  note(rig.send(put("/api/config/net", "{\"psk\":\"abcdefgh\",\"clear_psk\":true}").session(tok)));  // cross
  note(rig.send(get("/api/state")));                                         // auth
  note(rig.send(post("/api/reboot").session(tok).no_csrf()));                // csrf
  note(rig.send(get("/api/wifi/scan")));                                     // forbidden
  note(rig.send(get("/api/nope")));                                          // not_found
  note(rig.send(post("/api/state").session(tok)));                           // method
  rig.ota_writer.fail_end = false;
  {
    api::Response resp;
    rig.ota.begin(4096, resp);                                               // (starts one)
    Req o = make(api::Method::Post, "/api/ota", "");
    o.ctype = "application/octet-stream";
    o.clen = "4096";
    o.session(tok);
    note(rig.send(o));                                                       // busy
    rig.ota.abort();
  }
  note(rig.send(post("/api/hvac", std::string(5000, ' ')).session(tok)));    // too_large
  for (int i = 0; i < 5; ++i) rig.send(post("/api/login", "{\"password\":\"nope nope\"}"));
  note(rig.send(post("/api/login", "{\"password\":\"nope nope\"}")));       // locked
  rig.store.fail_all_writes(true);
  note(rig.send(put("/api/config/unit", "{\"min_c\":20}").session(tok)));    // internal
  rig.store.fail_all_writes(false);
  rig.commands.result = api::Post::NotReady;
  note(rig.send(post("/api/hvac", "{\"power\":\"on\"}").session(tok)));     // not_ready
  rig.commands.result = api::Post::Ok;
  {
    api::Response resp;
    auto img = make_image(4096);
    img[0] = 0;
    rig.ota.begin(img.size(), resp);
    rig.ota.feed(img.data(), 200, resp);                                     // image
    note(Reply{[&] { Reply r; r.status = resp.status; r.body = std::string(resp.body()); return r; }()});
  }
  for (api::Err e : api::kAllErrors) {
    if (e == api::Err::Link) continue;
    bool found = false;
    for (const std::string& s : seen) found |= s == api::info(e).code;
    TEST_ASSERT_TRUE_MESSAGE(found, std::string(api::info(e).code).c_str());
  }
}

void test_size_limit_boundary() {
  Rig rig;
  const std::string tok = rig.new_session();
  // 4096 bytes: accepted by the size gate (the handler rejects the JSON).
  std::string b4096 = "{\"x\":\"" + std::string(4096 - 8, 'a') + "\"}";
  TEST_ASSERT_EQUAL_UINT(4096, b4096.size());
  Reply a = rig.send(post("/api/hvac", b4096).session(tok));
  TEST_ASSERT_TRUE(a.status != 413);
  TEST_ASSERT_EQUAL_UINT16(400, a.status);
  // 4097 bytes.
  std::string b4097 = b4096 + " ";
  a = rig.send(post("/api/hvac", b4097).session(tok));
  TEST_ASSERT_EQUAL_UINT16(413, a.status);
  EQ_STR("too_large", a.err());
  TEST_ASSERT_TRUE(rig.untouched());
}

void test_size_limit_by_declared_length() {
  Rig rig;
  const std::string tok = rig.new_session();
  Req r = post("/api/hvac", "").session(tok);
  r.clen = "4097";
  TEST_ASSERT_EQUAL_UINT16(413, rig.send(r).status);
  r.clen = "99999999999999999999999";
  TEST_ASSERT_EQUAL_UINT16(413, rig.send(r).status);
  r.clen = "18446744073709551615";
  TEST_ASSERT_EQUAL_UINT16(413, rig.send(r).status);
  r.clen = "4096";  // declared but the glue passed no body: mismatch
  TEST_ASSERT_EQUAL_UINT16(400, rig.send(r).status);
}

void test_size_limit_applies_to_every_non_stream_route() {
  Rig rig;
  const std::string tok = rig.new_session();
  const std::string big(4097, ' ');
  for (const char* p : {"/api/reboot", "/api/logout", "/api/factory-reset",
                        "/api/hvac/remote_temp", "/api/login"}) {
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(
        413, rig.send(post(p, big).session(tok)).status, p);
  }
  Req g = get("/api/state").session(tok);
  g.body = big;
  g.clen = "4097";
  TEST_ASSERT_EQUAL_UINT16(413, rig.send(g).status);
}

void test_auth_gate_comes_before_the_size_check() {
  Rig rig;
  const std::string big(5000, 'a');
  const Reply a = rig.send(post("/api/hvac", big));
  TEST_ASSERT_EQUAL_UINT16(401, a.status);
  TEST_ASSERT_TRUE(rig.untouched());
}

void test_bad_content_length_header() {
  Rig rig;
  const std::string tok = rig.new_session();
  for (const char* bad : {"abc", "-1", "1,2", " 5", "0x5", "5.0"}) {
    Req r = post("/api/hvac", "{}").session(tok);
    r.clen = bad;
    const Reply a = rig.send(r);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, bad);
    EQ_STR("format", a.err());
  }
  Req r = post("/api/hvac", "{}").session(tok);
  r.clen = "3";  // body is 2 bytes
  EQ_STR("format", rig.send(r).err());
  r.clen = "2";
  EQ_STR("invalid", rig.send(r).err());  // empty patch, past the size gate
}

void test_content_type_is_enforced_on_non_get() {
  Rig rig;
  const std::string tok = rig.new_session();
  const char* bad[] = {"", "text/plain", "application/x-www-form-urlencoded",
                       "multipart/form-data", "application/jsonx",
                       "application/octet-stream"};
  for (const char* t : bad) {
    for (const char* p : {"/api/hvac", "/api/reboot", "/api/logout",
                          "/api/factory-reset"}) {
      const Reply a =
          rig.send(post(p, "{\"confirm\":\"reset\"}").session(tok).type(t));
      TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, p);
      EQ_STR("json", a.err());
    }
  }
  TEST_ASSERT_TRUE(rig.untouched());
  // Parameters and case are fine.
  const Reply ok = rig.send(post("/api/hvac", "{\"power\":\"on\"}")
                                .session(tok)
                                .type("Application/JSON; charset=UTF-8"));
  TEST_ASSERT_EQUAL_UINT16(202, ok.status);
}

void test_json_routes_need_a_body() {
  Rig rig;
  const std::string tok = rig.new_session();
  for (const char* p : {"/api/hvac", "/api/hvac/remote_temp",
                        "/api/factory-reset"}) {
    const Reply a = rig.send(post(p, "").session(tok));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, p);
    EQ_STR("json", a.err());
  }
  for (const char* p : {"/api/config/net", "/api/config/mqtt",
                        "/api/config/unit", "/api/config/env",
                        "/api/debug", "/api/auth/password"}) {
    const Reply a = rig.send(put(p, "").session(tok));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, p);
    EQ_STR("json", a.err());
  }
}

void test_optional_body_routes_accept_empty_body() {
  Rig rig;
  const std::string tok = rig.new_session();
  TEST_ASSERT_EQUAL_UINT16(202, rig.send(post("/api/reboot").session(tok)).status);
  Rig rig2;
  const Reply a = rig2.send(post("/api/logout").session(rig2.new_session()));
  TEST_ASSERT_EQUAL_UINT16(204, a.status);
}

void test_hello_shape_and_flags() {
  Rig rig;
  rig.settings.update(settings::NetPatch{});
  Reply a = rig.send(get("/api/hello"));
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  TEST_ASSERT_TRUE(a.ctype == api::ContentType::Json);
  TEST_ASSERT_TRUE(a.cache == api::CacheControl::NoStore);
  json::Document d;
  TEST_ASSERT_TRUE(d.parse(a.body).ok());
  TEST_ASSERT_EQUAL_UINT(7, d.root().size());
  TEST_ASSERT_TRUE(d.root().get("name").is_string());
  EQ_STR("1.2.3", a.str("fw"));
  EQ_STR("en", a.str("lang"));
  TEST_ASSERT_EQUAL(false, d.root().get("setup").as_bool().value());
  TEST_ASSERT_EQUAL(true, d.root().get("auth_required").as_bool().value());
  TEST_ASSERT_EQUAL(true, d.root().get("admin_set").as_bool().value());
  // name is the hostname
  EQ_STR(std::string(rig.settings.net().hostname.view()), a.str("name"));

  // A valid session clears auth_required.
  a = rig.send(get("/api/hello").session(rig.new_session()));
  json::Document d2;
  TEST_ASSERT_TRUE(d2.parse(a.body).ok());
  TEST_ASSERT_EQUAL(false, d2.root().get("auth_required").as_bool().value());

  // A bogus or foreign cookie does not.
  for (const char* c : {"sid=00000000000000000000000000000000", "sid=zz",
                        "other=1", "sid=a; sid=b"}) {
    Req r = get("/api/hello");
    r.cookie = c;
    json::Document d3;
    const Reply b = rig.send(r);
    TEST_ASSERT_TRUE(d3.parse(b.body).ok());
    TEST_ASSERT_EQUAL_MESSAGE(true, d3.root().get("auth_required").as_bool().value(), c);
  }
}

bool admin_set_of(Rig& rig, Req r) {
  const Reply a = rig.send(r);  // the document views a.body: keep it alive
  json::Document d;
  TEST_ASSERT_TRUE(d.parse(a.body).ok());
  return d.root().get("admin_set").as_bool().value();
}

void test_hello_admin_set_follows_the_stored_password() {
  Rig rig(false);  // first boot: no admin password yet
  TEST_ASSERT_FALSE(admin_set_of(rig, get("/api/hello")));
  rig.set_admin();
  TEST_ASSERT_TRUE(admin_set_of(rig, get("/api/hello")));
  // The flag describes the device, not the caller.
  TEST_ASSERT_TRUE(admin_set_of(rig, get("/api/hello").session(rig.new_session())));
}

void test_hello_setup_flag_needs_setup_mode_and_ap() {
  for (bool active : {false, true}) {
    for (bool ap : {false, true}) {
      Rig rig;
      rig.setup.active = active;
      Req r = get("/api/hello");
      if (ap) r.ap();
      const Reply a = rig.send(r);
      json::Document d;
      TEST_ASSERT_TRUE(d.parse(a.body).ok());
      TEST_ASSERT_EQUAL(active && ap, d.root().get("setup").as_bool().value());
    }
  }
}

// What the SPA picks its first view from (web/src/util.js entryView).
void test_hello_states_of_an_unclaimed_device() {
  struct Case {
    bool window;
    bool ap;
    bool want_setup;
  };
  const Case cases[] = {{true, true, true},     // setup form
                        {false, true, false},   // closed: hold the button
                        {true, false, false},   // station side: same notice
                        {false, false, false}};
  for (const Case& c : cases) {
    Rig rig(false);
    rig.setup.active = c.window;
    Req r = get("/api/hello");
    if (c.ap) r.ap();
    const Reply a = rig.send(r);
    json::Document d;
    TEST_ASSERT_TRUE(d.parse(a.body).ok());
    TEST_ASSERT_EQUAL_UINT(7, d.root().size());  // nothing new to leak
    TEST_ASSERT_EQUAL(c.want_setup, d.root().get("setup").as_bool().value());
    TEST_ASSERT_FALSE(d.root().get("admin_set").as_bool().value());
    TEST_ASSERT_FALSE(d.root().get("auth_fault").as_bool().value());
    TEST_ASSERT_TRUE(d.root().get("auth_required").as_bool().value());
  }
}

void test_hello_name_is_json_escaped() {
  Rig rig;
  const Reply a = rig.send(get("/api/hello"));
  TEST_ASSERT_TRUE(a.parses());
}

// --- engine with a custom table -------------------------------------------

int g_calls = 0;

void counting_handler(const api::HandlerArgs&, api::Response& r) {
  ++g_calls;
  api::respond_ok(r, 200);
}
void silent_handler(const api::HandlerArgs&, api::Response&) { ++g_calls; }
void broken_handler(const api::HandlerArgs&, api::Response& r) {
  ++g_calls;
  auto w = r.json_writer();
  w.begin_object().key("a");  // never closed
  api::respond_json(r, 200, w);
}

struct MiniRig {
  MiniRig() : sessions(random), router(clock, sessions, setup) {
    static const api::Route table[] = {
        {api::Method::Get, "/api/open", api::AuthClass::None,
         api::RouteKind::Handler, api::BodyMode::None, &counting_handler},
        {api::Method::Get, "/api/closed", api::AuthClass::Session,
         api::RouteKind::Handler, api::BodyMode::None, &counting_handler},
        {api::Method::Post, "/api/closed", api::AuthClass::Session,
         api::RouteKind::Handler, api::BodyMode::JsonOptional,
         &counting_handler},
        {api::Method::Get, "/api/readable", api::AuthClass::Read,
         api::RouteKind::Handler, api::BodyMode::None, &counting_handler},
        {api::Method::Get, "/api/setupish", api::AuthClass::Setup,
         api::RouteKind::Handler, api::BodyMode::None, &counting_handler},
        {api::Method::Get, "/api/silent", api::AuthClass::None,
         api::RouteKind::Handler, api::BodyMode::None, &silent_handler},
        {api::Method::Get, "/api/broken", api::AuthClass::None,
         api::RouteKind::Handler, api::BodyMode::None, &broken_handler},
        {api::Method::Get, "/api/files/*", api::AuthClass::Session,
         api::RouteKind::Asset, api::BodyMode::None, nullptr},
    };
    g_calls = 0;
    router.add_group(api::RouteGroup{table, sizeof table / sizeof table[0], nullptr});
  }
  api::Outcome send(const Req& r, api::Response& resp) {
    return router.handle(r.view(), resp);
  }
  fakes::FakeClock clock;
  auth::fakes::FakeRandom random{5};
  fakes::ApiFakeSetup setup;
  auth::SessionTable sessions;
  api::Router router;
};

struct OpenSwitch final : api::IOpenRead {
  bool on = false;
  bool open_read() const override { return on; }
};

// A Read route is closed until the router is given a switch AND it is on.
void test_read_routes_stay_closed_without_a_switch() {
  MiniRig m;
  api::Response resp;
  m.send(get("/api/readable"), resp);
  TEST_ASSERT_EQUAL_UINT16(401, resp.status);

  OpenSwitch sw;
  m.router.set_open_read(&sw);
  m.send(get("/api/readable"), resp);
  TEST_ASSERT_EQUAL_UINT16(401, resp.status);
  TEST_ASSERT_EQUAL_INT(0, g_calls);

  sw.on = true;
  m.send(get("/api/readable"), resp);
  TEST_ASSERT_EQUAL_UINT16(200, resp.status);
  m.send(get("/api/readable").ap(), resp);
  TEST_ASSERT_EQUAL_UINT16(401, resp.status);
  m.send(get("/api/closed"), resp);  // the switch opens nothing else
  TEST_ASSERT_EQUAL_UINT16(401, resp.status);
  TEST_ASSERT_EQUAL_INT(1, g_calls);

  sw.on = false;  // read again on every request
  m.send(get("/api/readable"), resp);
  TEST_ASSERT_EQUAL_UINT16(401, resp.status);
  TEST_ASSERT_EQUAL_INT(1, g_calls);
}

void test_handler_never_runs_before_authorize_allows() {
  MiniRig m;
  api::Response resp;
  m.send(get("/api/closed"), resp);
  TEST_ASSERT_EQUAL_UINT16(401, resp.status);
  m.send(post("/api/closed").no_csrf(), resp);
  TEST_ASSERT_EQUAL_UINT16(401, resp.status);  // gate first, csrf second
  m.send(get("/api/setupish"), resp);
  TEST_ASSERT_EQUAL_UINT16(403, resp.status);
  m.send(get("/api/setupish").ap(), resp);
  TEST_ASSERT_EQUAL_UINT16(403, resp.status);
  TEST_ASSERT_EQUAL_INT(0, g_calls);

  const auto tok = m.sessions.create(m.clock.now_us());
  m.send(post("/api/closed").session(std::string(tok->view())).no_csrf(), resp);
  TEST_ASSERT_EQUAL_UINT16(403, resp.status);
  TEST_ASSERT_EQUAL_INT(0, g_calls);
  m.send(post("/api/closed").session(std::string(tok->view())), resp);
  TEST_ASSERT_EQUAL_UINT16(200, resp.status);
  TEST_ASSERT_EQUAL_INT(1, g_calls);
  // A session does not open a setup route.
  m.send(get("/api/setupish").session(std::string(tok->view())).ap(), resp);
  TEST_ASSERT_EQUAL_UINT16(403, resp.status);
  m.setup.active = true;
  m.send(get("/api/setupish").ap(), resp);
  TEST_ASSERT_EQUAL_UINT16(200, resp.status);
  m.send(get("/api/setupish"), resp);  // setup mode but via STA
  TEST_ASSERT_EQUAL_UINT16(403, resp.status);
  TEST_ASSERT_EQUAL_INT(2, g_calls);
}

void test_asset_routes_obey_their_auth_class_too() {
  MiniRig m;
  api::Response resp;
  api::Outcome o = m.send(get("/api/files/a.txt"), resp);
  TEST_ASSERT_TRUE(o.action == Action::Respond);
  TEST_ASSERT_EQUAL_UINT16(401, resp.status);
  const auto tok = m.sessions.create(m.clock.now_us());
  o = m.send(get("/api/files/a.txt").session(std::string(tok->view())), resp);
  TEST_ASSERT_TRUE(o.action == Action::Asset);
  TEST_ASSERT_EQUAL_UINT16(0, resp.status);
}

void test_a_silent_handler_still_gets_a_reply() {
  MiniRig m;
  api::Response resp;
  m.send(get("/api/silent"), resp);
  TEST_ASSERT_EQUAL_INT(1, g_calls);
  TEST_ASSERT_EQUAL_UINT16(500, resp.status);
  EQ_STR("internal", std::string(resp.body()).substr(10, 8));
}

void test_a_broken_body_is_replaced_by_500() {
  MiniRig m;
  api::Response resp;
  m.send(get("/api/broken"), resp);
  TEST_ASSERT_EQUAL_UINT16(500, resp.status);
  json::Document d;
  TEST_ASSERT_TRUE(d.parse(resp.body()).ok());
}

void test_router_group_limit() {
  MiniRig m;
  api::RouteGroup g;
  TEST_ASSERT_FALSE(m.router.add_group(g));  // empty
  const api::Route r{api::Method::Get, "/x", api::AuthClass::None,
                     api::RouteKind::Handler, api::BodyMode::None,
                     &counting_handler};
  g.routes = &r;
  g.count = 1;
  TEST_ASSERT_TRUE(m.router.add_group(g));
  TEST_ASSERT_TRUE(m.router.add_group(g));
  TEST_ASSERT_TRUE(m.router.add_group(g));
  TEST_ASSERT_FALSE(m.router.add_group(g));  // 4 groups at most
}

void test_response_is_reset_per_request() {
  MiniRig m;
  api::Response resp;
  resp.status = 999;
  resp.retry_after_s = 77;
  resp.location = "x";
  m.send(get("/api/open"), resp);
  TEST_ASSERT_EQUAL_UINT16(200, resp.status);
  TEST_ASSERT_EQUAL_UINT32(0, resp.retry_after_s);
  TEST_ASSERT_TRUE(resp.location.empty());
}

}  // namespace

void run_router_tests() {
  RUN_TEST(test_unknown_api_paths_are_404_json);
  RUN_TEST(test_unknown_api_path_in_setup_ap_is_not_redirected);
  RUN_TEST(test_wrong_method_is_405_with_allow);
  RUN_TEST(test_405_does_not_need_a_session);
  RUN_TEST(test_assets_are_reported_to_the_glue);
  RUN_TEST(test_asset_traversal_never_reaches_the_glue);
  RUN_TEST(test_spa_fallback_for_unknown_get_on_sta);
  RUN_TEST(test_non_get_unknown_non_api_is_404);
  RUN_TEST(test_captive_redirect_only_on_the_ap);
  RUN_TEST(test_captive_redirect_for_any_unknown_get_on_the_ap);
  RUN_TEST(test_captive_redirect_does_not_need_setup_mode);
  RUN_TEST(test_head_on_the_ap_follows_the_captive_rule);
  RUN_TEST(test_event_stream_outcome_carries_the_session);
  RUN_TEST(test_every_error_code_is_reachable);
  RUN_TEST(test_size_limit_boundary);
  RUN_TEST(test_size_limit_by_declared_length);
  RUN_TEST(test_size_limit_applies_to_every_non_stream_route);
  RUN_TEST(test_auth_gate_comes_before_the_size_check);
  RUN_TEST(test_bad_content_length_header);
  RUN_TEST(test_content_type_is_enforced_on_non_get);
  RUN_TEST(test_json_routes_need_a_body);
  RUN_TEST(test_optional_body_routes_accept_empty_body);
  RUN_TEST(test_hello_shape_and_flags);
  RUN_TEST(test_hello_admin_set_follows_the_stored_password);
  RUN_TEST(test_hello_setup_flag_needs_setup_mode_and_ap);
  RUN_TEST(test_hello_states_of_an_unclaimed_device);
  RUN_TEST(test_hello_name_is_json_escaped);
  RUN_TEST(test_handler_never_runs_before_authorize_allows);
  RUN_TEST(test_read_routes_stay_closed_without_a_switch);
  RUN_TEST(test_asset_routes_obey_their_auth_class_too);
  RUN_TEST(test_a_silent_handler_still_gets_a_reply);
  RUN_TEST(test_a_broken_body_is_replaced_by_500);
  RUN_TEST(test_router_group_limit);
  RUN_TEST(test_response_is_reset_per_request);
}
