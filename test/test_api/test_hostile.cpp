#include <unity.h>

#include <cctype>
#include <cstring>
#include <string>
#include <vector>

#include "api_rig.hpp"
#include "api_suites.hpp"

using namespace apitest;

namespace {

struct Rng {
  uint64_t s;
  uint32_t next() {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return uint32_t(s >> 33);
  }
  size_t below(size_t n) { return n == 0 ? 0 : next() % n; }
  bool coin(unsigned pct = 50) { return next() % 100 < pct; }
  template <class T, size_t N>
  const T& pick(const T (&a)[N]) {
    return a[below(N)];
  }
};

const char* kPaths[] = {
    "/",
    "/assets/app.js",
    "/api/hello",
    "/api/logout",
    "/api/state",
    "/api/events",
    "/api/hvac",
    "/api/hvac/remote_temp",
    "/api/config/net",
    "/api/config/mqtt",
    "/api/config/unit",
    "/api/config/env",
    "/api/auth/password",
    "/api/wifi/scan",
    "/api/setup",
    "/api/log",
    "/api/debug",
    "/api/ota",
    "/api/reboot",
    "/api/factory-reset",
    "/generate_204",
    "/hotspot-detect.html",
    "/nothing",
    "/api/nothing",
};

const char* kJunk[] = {"", "/", "x", "%2e%2e", "\\", "?a=b", "#", "..", "//",
                       "%00", " ", "\t", "\xff", "/..", "/./", "%"};

std::string mutate_path(Rng& r) {
  std::string p = r.pick(kPaths);
  switch (r.below(8)) {
    case 0: p += r.pick(kJunk); break;
    case 1:
      if (!p.empty()) p[r.below(p.size())] = char(r.next());
      break;
    case 2:
      for (char& c : p) c = char(std::toupper(static_cast<unsigned char>(c)));
      break;
    case 3: p.insert(r.below(p.size() + 1), r.pick(kJunk)); break;
    case 4: p += std::string(r.below(400), 'a'); break;
    default: break;  // most requests keep a real path
  }
  return p;
}

const char* kKeys[] = {"power", "mode",   "setpoint", "fan",       "vane",
                       "wide_vane", "temp", "ssid",    "psk",       "hostname",
                       "host",  "port",   "user",     "password",  "base_topic",
                       "min_c", "max_c",  "step",     "temp_offset_c",
                       "altitude_m", "current", "new", "confirm",
                       "mqtt_log", "packets", "log_level", "admin_password",
                       "clear_psk", "clear_password", "discovery",
                       "env_interval_s", "remote_temp_timeout_s", "x",
                       "vent_iaq_on", "vent_iaq_off", "vent_rh_on",
                       "vent_rh_off", "humid_rh_on", "humid_rh_off",
                       "demand_dwell_s"};
const char* kVals[] = {"true",      "false",       "null",     "0",
                       "-1",        "22",          "22.5",     "1e999",
                       "-1e999",    "1e30",        "4294967296",
                       "99999999999999999999999",  "\"\"",     "\"on\"",
                       "\"cool\"",  "\"reset\"",   "\"heat\"", "\"a\\u0000b\"",
                       "\"\\u0001\"", "[]",        "{}",       "[1,2,3]",
                       "\"0123456789012345678901234567890123456789012345678901234567890123456789\"",
                       "\"<script>\"", "\"\\\"\"", "\"\\\\\"", "65535", "16",
                       "31",        "0.5",         "\"1\"",    "\"debug\""};

std::string make_body(Rng& r) {
  switch (r.below(10)) {
    case 0: return "";
    case 1: return "{}";
    case 2: {  // raw bytes
      std::string b(r.below(120), '\0');
      for (char& c : b) c = char(r.next());
      return b;
    }
    case 3: {  // deep nesting
      const size_t d = r.below(12);
      return std::string(d, '[') + std::string(d, ']');
    }
    case 4: return std::string(r.below(5000), ' ') + "{}";
    default: {
      std::string b = "{";
      const size_t n = r.below(6);
      std::vector<std::string> used;
      for (size_t i = 0; i < n; ++i) {
        std::string k = r.pick(kKeys);
        bool dup = false;
        for (const auto& u : used) dup |= u == k;
        if (dup && r.coin(90)) continue;
        used.push_back(k);
        if (b.size() > 1) b += ",";
        b += "\"" + k + "\":" + r.pick(kVals);
      }
      if (r.coin(5)) b.pop_back();  // truncated
      else b += "}";
      return b;
    }
  }
}

const char* kTypes[] = {"application/json", "application/json", "application/json",
                        "Application/JSON; charset=utf-8", "text/plain", "",
                        "application/octet-stream", "application/json\r\nX: y",
                        "multipart/form-data; boundary=a"};

Req make_request(Rng& r, const std::string& valid_cookie, bool use_valid) {
  Req q;
  q.method = api::Method(r.below(6));
  q.path = mutate_path(r);
  if (r.coin(10)) q.query = r.coin() ? "since=7" : std::string(r.below(300), 'q');
  if (r.coin(20)) q.query = "since=" + std::to_string(r.next());
  q.body = make_body(r);
  q.xe4m = r.coin(80) ? "1" : r.pick(kJunk);
  q.ctype = r.pick(kTypes);
  switch (r.below(6)) {
    case 0: q.clen = ""; break;
    case 1: q.clen = std::to_string(r.below(5000)); break;
    case 2: q.clen = r.pick(kJunk); break;
    case 3: q.clen = "99999999999999999999999"; break;
    default: q.clen = std::to_string(q.body.size()); break;
  }
  if (use_valid && r.coin(85)) {
    q.cookie = "sid=" + valid_cookie;
    if (r.coin(10)) q.cookie += "; sid=" + valid_cookie;
  } else {
    switch (r.below(6)) {
      case 0: q.cookie = ""; break;
      case 1: q.cookie = "sid=" + std::string(32, 'a'); break;
      case 2: q.cookie = "sid=" + std::string(r.below(6000), 'b'); break;
      case 3: q.cookie = std::string("sid=\x01\x02", 6); break;
      case 4: q.cookie = r.pick(kJunk); break;
      default: q.cookie = "x=y"; break;
    }
  }
  q.iface = r.coin() ? api::Interface::Ap : api::Interface::Sta;
  return q;
}

void test_fuzz_without_credentials_never_changes_anything() {
  Rig rig;
  Rng rng{0x1234abcd};
  const unsigned writes = rig.store.writes();
  for (int i = 0; i < 20000; ++i) {
    Req q = make_request(rng, "", false);
    // /api/login is exercised separately (each try costs a key derivation).
    if (q.path.rfind("/api/login", 0) == 0) continue;
    const Reply a = rig.send(q);
    if (q.path.rfind("/api/", 0) == 0 && q.path != "/api/hello") {
      TEST_ASSERT_TRUE_MESSAGE(a.status != 200 && a.status != 202 && a.status != 204,
                               q.path.c_str());
      TEST_ASSERT_TRUE_MESSAGE(a.out.action == api::Action::Respond, q.path.c_str());
    }
    if (a.out.action == api::Action::Asset) {
      // The glue only ever sees clean paths.
      TEST_ASSERT_TRUE(q.path.find('\\') == std::string::npos);
      TEST_ASSERT_TRUE(q.path.find('%') == std::string::npos);
      TEST_ASSERT_TRUE(q.path.find('\0') == std::string::npos);
    }
  }
  TEST_ASSERT_EQUAL_UINT(writes, rig.store.writes());
  TEST_ASSERT_EQUAL_UINT(0, rig.commands.total());
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
  TEST_ASSERT_EQUAL_UINT(0, rig.debug.apply_calls);
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.begin_calls);
  TEST_ASSERT_EQUAL_UINT(0, rig.wifi.start_calls);
  TEST_ASSERT_EQUAL_UINT(0, rig.sessions.size());
  TEST_ASSERT_EQUAL_INT(0, rig.crypto.pbkdf2_calls);
}

void test_fuzz_in_an_open_setup_window_reaches_only_setup_routes() {
  Rig rig;
  rig.setup.active = true;
  Rng rng{0x77aa55};
  for (int i = 0; i < 20000; ++i) {
    Req q = make_request(rng, "", false);
    if (q.path.rfind("/api/login", 0) == 0) continue;
    rig.send(q);
  }
  TEST_ASSERT_EQUAL_UINT(0, rig.commands.total());
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
  TEST_ASSERT_EQUAL_UINT(0, rig.debug.apply_calls);
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.begin_calls);
  TEST_ASSERT_EQUAL_UINT(0, rig.sessions.size());
  // Random setup bodies cannot take over: an admin password is still there.
  TEST_ASSERT_TRUE(rig.settings.auth().len != 0);
}

void test_fuzz_with_a_session_always_answers_within_the_rules() {
  Rig rig;
  rig.setup.active = true;
  rig.state.snap.sys.fw = "1.0.0";
  rig.logs.add("hello");
  rig.wifi.entries = {fakes::ApiFakeWifi::entry("net", -50)};
  std::string tok = rig.new_session();
  Rng rng{0xfeed};
  unsigned answered = 0;
  for (int i = 0; i < 20000; ++i) {
    Req q = make_request(rng, tok, true);
    if (q.path.rfind("/api/login", 0) == 0) continue;
    // A logout in the stream must not end the run's privileges.
    if (!rig.sessions.validate(tok, rig.clock.now_us())) tok = rig.new_session();
    const Reply a = rig.send(q);  // shape, error table and secrets checked
    ++answered;
    (void)a;
  }
  TEST_ASSERT_TRUE(answered > 15000);
}

void test_oversized_headers_and_paths_are_harmless() {
  Rig rig;
  const std::string huge(200000, 'z');
  Req q = get("/api/state");
  q.cookie = "sid=" + huge;
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(q).status);
  q = get("/api/state");
  q.ctype = huge;
  q.xe4m = huge;
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(q).status);
  q = get("/" + huge);
  TEST_ASSERT_EQUAL_UINT16(404, rig.send(q).status);
  q = get("/api/" + huge);
  TEST_ASSERT_EQUAL_UINT16(404, rig.send(q).status);
  q = get("/api/log", huge);
  q.session(rig.new_session());
  TEST_ASSERT_EQUAL_UINT16(400, rig.send(q).status);
  q = post("/api/hvac", "{}");
  q.session(rig.new_session());
  q.ctype = huge;
  TEST_ASSERT_EQUAL_UINT16(400, rig.send(q).status);
  q = post("/api/hvac", "{}");
  q.session(rig.new_session());
  q.clen = huge;
  TEST_ASSERT_EQUAL_UINT16(400, rig.send(q).status);
  TEST_ASSERT_EQUAL_UINT(0, rig.commands.total());
}

void test_every_json_route_enforces_the_4096_byte_boundary() {
  const char* routes[][2] = {
      {"POST", "/api/hvac"},           {"POST", "/api/hvac/remote_temp"},
      {"PUT", "/api/config/net"},      {"PUT", "/api/config/mqtt"},
      {"PUT", "/api/config/unit"},     {"PUT", "/api/config/env"},
      {"PUT", "/api/auth/password"},   {"PUT", "/api/debug"},
      {"POST", "/api/factory-reset"},  // login: 1536, see test_admission
  };
  for (auto& r : routes) {
    for (size_t n : {size_t{4095}, size_t{4096}, size_t{4097}, size_t{8192}}) {
      Rig rig;
      std::string body(n, ' ');
      body[0] = '{';
      body[n - 1] = '}';
      const bool is_put = r[0][1] == 'U';
      Req q = is_put ? put(r[1], body) : post(r[1], body);
      q.session(rig.new_session());
      const Reply a = rig.send(q);
      if (n > 4096) {
        TEST_ASSERT_EQUAL_UINT16_MESSAGE(413, a.status, r[1]);
      } else {
        TEST_ASSERT_TRUE_MESSAGE(a.status != 413, r[1]);
      }
    }
  }
}

void test_strings_with_control_characters_never_get_through() {
  // One control character in every string field of every JSON route.
  struct C {
    const char* method;
    const char* path;
    const char* body;
  };
  const C cases[] = {
      {"POST", "/api/hvac", "{\"mode\":\"co\\u0001ol\"}"},
      {"PUT", "/api/config/net", "{\"hostname\":\"a\\u0001b\"}"},
      {"PUT", "/api/config/net", "{\"ssid\":\"a\\u0001b\"}"},
      {"PUT", "/api/config/net", "{\"psk\":\"abcdefg\\u0001h\"}"},
      {"PUT", "/api/config/net", "{\"ntp_server\":\"a\\u0001b\"}"},
      {"PUT", "/api/config/mqtt", "{\"host\":\"a\\u0001b\"}"},
      {"PUT", "/api/config/mqtt", "{\"user\":\"a\\u0001b\"}"},
      {"PUT", "/api/config/mqtt", "{\"password\":\"a\\u0001b\"}"},
      {"PUT", "/api/config/mqtt", "{\"base_topic\":\"a\\u0001b\"}"},
      {"PUT", "/api/config/mqtt", "{\"discovery_prefix\":\"a\\u0001b\"}"},
      {"PUT", "/api/debug", "{\"log_level\":\"in\\u0001fo\"}"},
      {"POST", "/api/factory-reset", "{\"confirm\":\"res\\u0001et\"}"},
  };
  for (const C& c : cases) {
    Rig rig;
    const std::string tok = rig.new_session();
    Req q = c.method[1] == 'U' ? put(c.path, c.body) : post(c.path, c.body);
    q.session(tok);
    const Reply a = rig.send(q);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, c.body);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.changes.count(), c.body);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.commands.total(), c.body);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.system.calls(), c.body);
  }
}

void test_replies_never_echo_request_text() {
  Rig rig;
  const std::string tok = rig.new_session();
  const std::string marker = "ZZ-ECHO-MARKER-ZZ";
  rig.secrets.push_back(marker);
  const char* paths[][2] = {{"POST", "/api/hvac"}, {"PUT", "/api/config/net"},
                            {"PUT", "/api/config/mqtt"}, {"PUT", "/api/debug"},
                            {"POST", "/api/factory-reset"},
                            {"PUT", "/api/auth/password"},
                            {"POST", "/api/hvac/remote_temp"},
                            {"POST", "/api/login"}};
  for (auto& p : paths) {
    // ssid, host and user are plain settings and legitimately read back.
    for (const char* key : {"power", "mode", "psk", "log_level", "confirm",
                            "current", "new", "temp", "password", "unknown"}) {
      const std::string body = "{\"" + std::string(key) + "\":\"" + marker + "\"}";
      Req q = p[0][1] == 'U' ? put(p[1], body) : post(p[1], body);
      q.session(tok);
      rig.send(q);  // the rig scans the reply for the marker
    }
    // Marker as a key, as a path, as a query and as a cookie.
    rig.send(put(p[1], "{\"" + marker + "\":1}").session(tok));
    rig.send(get("/api/" + marker).session(tok));
    rig.send(get("/api/log", "since=" + marker).session(tok));
    Req c = get("/api/state");
    c.cookie = "sid=" + marker;
    rig.send(c);
  }
}

}  // namespace

void run_hostile_tests() {
  RUN_TEST(test_fuzz_without_credentials_never_changes_anything);
  RUN_TEST(test_fuzz_in_an_open_setup_window_reaches_only_setup_routes);
  RUN_TEST(test_fuzz_with_a_session_always_answers_within_the_rules);
  RUN_TEST(test_oversized_headers_and_paths_are_harmless);
  RUN_TEST(test_every_json_route_enforces_the_4096_byte_boundary);
  RUN_TEST(test_strings_with_control_characters_never_get_through);
  RUN_TEST(test_replies_never_echo_request_text);
}
