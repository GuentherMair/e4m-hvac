#include <unity.h>

#include <string>

#include "api_rig.hpp"
#include "api_suites.hpp"
#include "e4m/api/throttle.hpp"
#include "e4m/logbus/redact.hpp"

using namespace apitest;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

Reply scan(Rig& rig) { return rig.send(get("/api/wifi/scan").ap()); }

void open_setup(Rig& rig) { rig.setup.active = true; }

// --- scan ------------------------------------------------------------------

void test_scan_starts_one_scan_and_lists_results() {
  Rig rig;
  open_setup(rig);
  Reply a = scan(rig);
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR("{\"scanning\":true,\"aps\":[]}", a.body);
  TEST_ASSERT_EQUAL_UINT(1, rig.wifi.start_calls);

  rig.wifi.entries = {fakes::ApiFakeWifi::entry("weak", -80, false),
                      fakes::ApiFakeWifi::entry("strong", -40),
                      fakes::ApiFakeWifi::entry("strong", -70),  // duplicate
                      fakes::ApiFakeWifi::entry("mid", -60)};
  rig.clock.advance_us(5 * kSec);
  a = scan(rig);
  EQ_STR("{\"scanning\":true,\"aps\":[{\"ssid\":\"strong\",\"rssi\":-40,"
         "\"secure\":true},{\"ssid\":\"mid\",\"rssi\":-60,\"secure\":true},"
         "{\"ssid\":\"weak\",\"rssi\":-80,\"secure\":false}]}",
         a.body);
  TEST_ASSERT_EQUAL_UINT(2, rig.wifi.start_calls);
}

void test_scan_is_rate_limited_to_one_start_per_five_seconds() {
  Rig rig;
  open_setup(rig);
  scan(rig);
  TEST_ASSERT_EQUAL_UINT(1, rig.wifi.start_calls);
  for (int i = 0; i < 20; ++i) {
    rig.clock.advance_us(kSec / 5);
    const Reply a = scan(rig);
    TEST_ASSERT_EQUAL_UINT16(200, a.status);  // cached results, no new scan
  }
  TEST_ASSERT_EQUAL_UINT(1, rig.wifi.start_calls);
  rig.clock.advance_us(5 * kSec - 20 * (kSec / 5) - 1);
  scan(rig);
  TEST_ASSERT_EQUAL_UINT(1, rig.wifi.start_calls);
  rig.clock.advance_us(1);
  scan(rig);
  TEST_ASSERT_EQUAL_UINT(2, rig.wifi.start_calls);
}

void test_a_running_scan_is_not_restarted() {
  Rig rig;
  open_setup(rig);
  rig.wifi.is_running = true;
  const Reply a = scan(rig);
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  TEST_ASSERT_NOT_NULL(strstr(a.body.c_str(), "\"scanning\":true"));
  TEST_ASSERT_EQUAL_UINT(0, rig.wifi.start_calls);
}

void test_scan_driver_refusal_is_503_and_retryable() {
  Rig rig;
  open_setup(rig);
  rig.wifi.start_ok = false;
  Reply a = scan(rig);
  TEST_ASSERT_EQUAL_UINT16(503, a.status);
  EQ_STR("not_ready", a.err());
  rig.wifi.start_ok = true;
  a = scan(rig);  // no 5 s penalty for a failed start
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  TEST_ASSERT_EQUAL_UINT(2, rig.wifi.start_calls);
}

void test_scan_caps_at_20_and_escapes_ssids() {
  Rig rig;
  open_setup(rig);
  for (int i = 0; i < 40; ++i) {
    // Quotes and backslashes double in size when escaped.
    std::string ssid(32, i % 2 ? '"' : '\\');
    ssid[0] = static_cast<char>('a' + i % 26);
    ssid[1] = static_cast<char>('A' + i / 26);
    rig.wifi.entries.push_back(fakes::ApiFakeWifi::entry(ssid, int8_t(-30 - i)));
  }
  const Reply a = scan(rig);
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  json::BasicDocument<256> d;
  TEST_ASSERT_TRUE(d.parse(a.body, json::ParseLimits{256, 6, 4096}).ok());
  TEST_ASSERT_EQUAL_UINT(20, d.root().get("aps").size());
  TEST_ASSERT_TRUE(a.body.size() < api::kResponseBodyMax);
}

void test_scan_drops_unusable_ssids_and_keeps_markup_inert() {
  Rig rig;
  open_setup(rig);
  rig.wifi.entries = {fakes::ApiFakeWifi::entry("<script>alert(1)</script>", -50),
                      fakes::ApiFakeWifi::entry(std::string("a\0b", 3), -40),
                      fakes::ApiFakeWifi::entry("bad\xff\xfe", -45),
                      fakes::ApiFakeWifi::entry("tab\there", -46),
                      fakes::ApiFakeWifi::entry("", -30)};
  const Reply a = scan(rig);
  json::Document d;
  TEST_ASSERT_TRUE(d.parse(a.body).ok());
  TEST_ASSERT_EQUAL_UINT(1, d.root().get("aps").size());
  char buf[64];
  d.root().get("aps").at(0).get("ssid").unescape(buf, sizeof buf);
  EQ_STR("<script>alert(1)</script>", buf);
}

struct Ctx {
  bool setup;
  bool ap;
  bool session;
};

void test_scan_and_setup_open_only_in_setup_mode_on_the_ap() {
  const Ctx cases[] = {
      {false, false, false}, {false, true, false}, {true, false, false},
      {false, false, true},  {false, true, true},  {true, false, true},
      {true, true, true},    {true, true, false},
  };
  for (const Ctx& c : cases) {
    Rig rig;
    rig.setup.active = c.setup;
    Req r = get("/api/wifi/scan");
    if (c.ap) r.ap();
    if (c.session) r.session(rig.new_session());
    const Reply a = rig.send(r);
    // A session never substitutes for setup mode on the AP.
    const bool open = c.setup && c.ap;
    TEST_ASSERT_EQUAL_UINT16(open ? 200 : 403, a.status);
    if (!open) {
      EQ_STR("forbidden", a.err());
      TEST_ASSERT_EQUAL_UINT(0, rig.wifi.start_calls);
    }
  }
}

// --- setup -----------------------------------------------------------------

std::string setup_body(const std::string& ssid, const std::string& psk,
                       const std::string& admin = "",
                       const std::string& host = "") {
  std::string b = "{\"ssid\":\"" + ssid + "\",\"psk\":\"" + psk + "\"";
  if (!host.empty()) b += ",\"hostname\":\"" + host + "\"";
  if (!admin.empty()) b += ",\"admin_password\":\"" + admin + "\"";
  return b + "}";
}

Reply do_setup(Rig& rig, const std::string& body) {
  return rig.send(post("/api/setup", body).ap());
}

bool admin_matches(Rig& rig, const std::string& pw) {
  const settings::AuthRecord& rec = rig.settings.auth();
  if (rec.len == 0) return false;
  const auto parsed = auth::deserialize(rec.data.data(), rec.len);
  return parsed && auth::verify(*parsed, pw, rig.soft_crypto);
}

void test_first_boot_setup_stores_wifi_and_admin_password() {
  Rig rig(false);
  open_setup(rig);
  rig.secrets.push_back("my-wifi-psk");
  rig.secrets.push_back("first admin pw");
  const Reply a = do_setup(
      rig, setup_body("Home", "my-wifi-psk", "first admin pw", "kitchen-ac"));
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  EQ_STR("{\"ok\":true}", a.body);
  EQ_STR("Home", rig.settings.net().ssid.view());
  EQ_STR("my-wifi-psk", rig.settings.net().psk.view());
  EQ_STR("kitchen-ac", rig.settings.net().hostname.view());
  TEST_ASSERT_TRUE(admin_matches(rig, "first admin pw"));
  TEST_ASSERT_FALSE(admin_matches(rig, "something else"));
  TEST_ASSERT_EQUAL_UINT(1, rig.changes.count(ConfigGroup::Net));
  TEST_ASSERT_EQUAL_UINT(1, rig.changes.count(ConfigGroup::Auth));
  // The state machine is told, with the password now set.
  TEST_ASSERT_EQUAL_UINT(1, rig.setup.saved.size());
  EQ_STR("Home", rig.setup.saved[0].ssid);
  EQ_STR("my-wifi-psk", rig.setup.saved[0].psk);
  TEST_ASSERT_TRUE(rig.setup.saved[0].admin_password_set);
}

void test_setup_with_open_network() {
  Rig rig(false);
  open_setup(rig);
  const Reply a = do_setup(rig, setup_body("OpenCafe", "", "first admin pw"));
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  TEST_ASSERT_TRUE(rig.settings.net().psk.empty());
  TEST_ASSERT_EQUAL_UINT(1, rig.setup.saved.size());
}

void test_setup_without_admin_password_when_one_exists() {
  Rig rig;  // a password exists (setup was opened by the button)
  open_setup(rig);
  const Reply a = do_setup(rig, setup_body("Home", "my-wifi-psk"));
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  TEST_ASSERT_TRUE(admin_matches(rig, kAdminPassword));  // untouched
  TEST_ASSERT_EQUAL_UINT(0, rig.changes.count(ConfigGroup::Auth));
  TEST_ASSERT_EQUAL_UINT(1, rig.changes.count(ConfigGroup::Net));
  TEST_ASSERT_TRUE(rig.setup.saved[0].admin_password_set);
}

void test_setup_cannot_replace_an_existing_admin_password() {
  Rig rig;
  open_setup(rig);
  const unsigned base = rig.store.writes();
  const Reply a = do_setup(rig, setup_body("Home", "my-wifi-psk", "attacker pw!!"));
  TEST_ASSERT_EQUAL_UINT16(400, a.status);
  EQ_STR("cross", a.err());
  EQ_STR("admin_password", a.field());
  TEST_ASSERT_TRUE(admin_matches(rig, kAdminPassword));
  TEST_ASSERT_EQUAL_UINT(base, rig.store.writes());
  TEST_ASSERT_TRUE(rig.setup.saved.empty());
}

void test_first_boot_needs_an_admin_password() {
  Rig rig(false);
  open_setup(rig);
  const Reply a = do_setup(rig, setup_body("Home", "my-wifi-psk"));
  TEST_ASSERT_EQUAL_UINT16(400, a.status);
  EQ_STR("invalid", a.err());
  EQ_STR("admin_password", a.field());
  TEST_ASSERT_TRUE(rig.untouched());
}

struct Bad {
  const char* body;
  const char* code;
  const char* field;
};

void test_setup_validation_stores_nothing() {
  const std::string ok_admin = "good admin pw";
  const Bad cases[] = {
      {"{\"psk\":\"abcdefgh\",\"admin_password\":\"good admin pw\"}", "invalid", "ssid"},
      {"{\"ssid\":\"x\",\"admin_password\":\"good admin pw\"}", "invalid", "psk"},
      {"{\"ssid\":\"\",\"psk\":\"abcdefgh\",\"admin_password\":\"good admin pw\"}", "invalid", "ssid"},
      {"{\"ssid\":5,\"psk\":\"abcdefgh\",\"admin_password\":\"good admin pw\"}", "invalid", "ssid"},
      {"{\"ssid\":\"x\",\"psk\":null,\"admin_password\":\"good admin pw\"}", "invalid", "psk"},
      {"{\"ssid\":\"x\",\"psk\":\"abcdefgh\",\"admin_password\":7}", "invalid", "admin_password"},
      {"{\"ssid\":\"x\",\"psk\":\"abcdefgh\",\"hostname\":3,\"admin_password\":\"good admin pw\"}", "invalid", "hostname"},
      {"{\"ssid\":\"abcdefghijklmnopqrstuvwxyz0123456\",\"psk\":\"abcdefgh\",\"admin_password\":\"good admin pw\"}", "length", "ssid"},
      {"{\"ssid\":\"a\\u0001\",\"psk\":\"abcdefgh\",\"admin_password\":\"good admin pw\"}", "format", "ssid"},
      {"{\"ssid\":\"a\\u0000\",\"psk\":\"abcdefgh\",\"admin_password\":\"good admin pw\"}", "format", "ssid"},
      {"{\"ssid\":\"x\",\"psk\":\"short\",\"admin_password\":\"good admin pw\"}", "length", "psk"},
      {"{\"ssid\":\"x\",\"psk\":\"1234567\",\"admin_password\":\"good admin pw\"}", "length", "psk"},
      {"{\"ssid\":\"x\",\"psk\":\"caf\xc3\xa9-caf\xc3\xa9\",\"admin_password\":\"good admin pw\"}", "format", "psk"},
      {"{\"ssid\":\"x\",\"psk\":\"abcdefgh\\n\",\"admin_password\":\"good admin pw\"}", "format", "psk"},
      {"{\"ssid\":\"x\",\"psk\":\"0123456789012345678901234567890123456789012345678901234567890123\",\"admin_password\":\"good admin pw\"}", "length", "psk"},
      {"{\"ssid\":\"x\",\"psk\":\"abcdefgh\",\"hostname\":\"-bad\",\"admin_password\":\"good admin pw\"}", "format", "hostname"},
      {"{\"ssid\":\"x\",\"psk\":\"abcdefgh\",\"hostname\":\"\",\"admin_password\":\"good admin pw\"}", "invalid", "hostname"},
      {"{\"ssid\":\"x\",\"psk\":\"abcdefgh\",\"admin_password\":\"short\"}", "length", "admin_password"},
      {"{\"ssid\":\"x\",\"psk\":\"abcdefgh\",\"admin_password\":\"bad\\u0001password\"}", "format", "admin_password"},
      {"{\"ssid\":\"x\",\"psk\":\"abcdefgh\",\"admin_password\":\"0123456789012345678901234567890123456789012345678901234567890123x\"}", "length", "admin_password"},
      {"{\"ssid\":\"x\",\"ssid\":\"y\",\"psk\":\"abcdefgh\",\"admin_password\":\"good admin pw\"}", "json", ""},
      {"[]", "invalid", ""},
      {"{}", "invalid", "ssid"},
  };
  for (const Bad& c : cases) {
    Rig rig(false);
    open_setup(rig);
    const Reply a = do_setup(rig, c.body);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, c.body);
    EQ_STR(c.code, a.err());
    if (c.field[0] != '\0') EQ_STR(c.field, a.field());
    // Nothing was stored and the net state machine heard nothing.
    TEST_ASSERT_TRUE_MESSAGE(rig.untouched(), c.body);
    TEST_ASSERT_TRUE(rig.settings.auth().len == 0);
  }
}

void test_setup_psk_boundaries() {
  for (size_t n : {size_t{8}, size_t{63}}) {
    Rig rig(false);
    open_setup(rig);
    const std::string psk(n, 'k');
    rig.secrets.push_back(psk);
    TEST_ASSERT_EQUAL_UINT16(
        202, do_setup(rig, setup_body("x", psk, "good admin pw")).status);
  }
}

// One PSK rule: both ways of setting it accept and refuse the same values.
void test_setup_and_net_config_report_a_psk_alike() {
  const struct {
    std::string json;
    int status_ok;  // 1: accepted
    const char* code;
  } cases[] = {
      {"", 1, ""},
      {"1234567", 0, "length"},
      {"12345678", 1, ""},
      {std::string(63, 'k'), 1, ""},
      {std::string(64, 'a'), 0, "length"},  // no raw 64 hex keys
      {std::string(65, 'a'), 0, "length"},
      {std::string(200, 'a'), 0, "length"},
      {"caf\xc3\xa9-caf\xc3\xa9", 0, "format"},
      {"abcdefgh\\n", 0, "format"},
      {"abcdefgh\\u007f", 0, "format"},
      {"abc\\u0001", 0, "length"},
  };
  for (const auto& c : cases) {
    Rig setup(false);
    open_setup(setup);
    const Reply a = do_setup(setup, setup_body("x", c.json, "good admin pw"));
    Rig config;
    const Reply b = config.send(
        put("/api/config/net", "{\"psk\":\"" + c.json + "\"}")
            .session(config.new_session()));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.status_ok ? 202 : 400, a.status,
                                     c.json.c_str());
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.status_ok ? 200 : 400, b.status,
                                     c.json.c_str());
    if (c.status_ok) continue;
    EQ_STR(c.code, a.err());
    EQ_STR(c.code, b.err());
    EQ_STR("psk", a.field());
    EQ_STR("psk", b.field());
    TEST_ASSERT_TRUE(setup.untouched());
  }
}

void test_setup_store_failure_does_not_tell_net() {
  Rig rig(false);
  open_setup(rig);
  rig.store.fail_all_writes(true);
  const Reply a = do_setup(rig, setup_body("x", "abcdefgh", "good admin pw"));
  TEST_ASSERT_EQUAL_UINT16(500, a.status);
  TEST_ASSERT_TRUE(rig.setup.saved.empty());
}

void test_setup_is_closed_outside_setup_mode_on_the_ap() {
  const Ctx cases[] = {
      {false, false, false}, {false, true, false}, {true, false, false},
      {false, false, true},  {false, true, true},  {true, false, true},
  };
  for (const Ctx& c : cases) {
    Rig rig(false);
    rig.setup.active = c.setup;
    Req r = post("/api/setup", setup_body("x", "abcdefgh", "good admin pw"));
    if (c.ap) r.ap();
    if (c.session) r.session(rig.new_session());
    const Reply a = rig.send(r);
    TEST_ASSERT_EQUAL_UINT16(403, a.status);
    EQ_STR("forbidden", a.err());
    TEST_ASSERT_EQUAL_UINT(0, rig.changes.count());
    TEST_ASSERT_TRUE(rig.settings.auth().len == 0);
    TEST_ASSERT_TRUE(rig.setup.saved.empty());
  }
}

void test_setup_closes_the_moment_setup_mode_ends() {
  Rig rig;
  open_setup(rig);
  TEST_ASSERT_EQUAL_UINT16(202, do_setup(rig, setup_body("a", "abcdefgh")).status);
  rig.setup.active = false;  // the net state machine closed the window
  TEST_ASSERT_EQUAL_UINT16(403, do_setup(rig, setup_body("b", "abcdefgh")).status);
  TEST_ASSERT_EQUAL_UINT16(403, scan(rig).status);
  EQ_STR("a", rig.settings.net().ssid.view());
}

void test_setup_needs_the_csrf_header() {
  Rig rig(false);
  open_setup(rig);
  const Reply a = rig.send(
      post("/api/setup", setup_body("x", "abcdefgh", "good admin pw")).ap().no_csrf());
  TEST_ASSERT_EQUAL_UINT16(403, a.status);
  EQ_STR("csrf", a.err());
  TEST_ASSERT_TRUE(rig.untouched());
}

// --- rate limit ------------------------------------------------------------

const char* const kGoodSetup = "{\"ssid\":\"x\",\"psk\":\"abcdefgh\"}";

Reply good_setup(Rig& rig) { return do_setup(rig, kGoodSetup); }

void to_time(Rig& rig, uint64_t at_us) {
  rig.clock.advance_us(at_us - rig.clock.now_us());
}

// Five attempts at t0, +10 ... +40 s; each leaves the window 60 s later.
void run_rolling_window(uint64_t start) {
  Rig rig;
  open_setup(rig);
  rig.clock.advance_us(start);
  const uint64_t t0 = rig.clock.now_us();
  for (int i = 0; i < 5; ++i) {
    to_time(rig, t0 + i * 10 * kSec);
    TEST_ASSERT_EQUAL_UINT16(202, good_setup(rig).status);
  }
  Reply a = good_setup(rig);
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  EQ_STR("locked", a.err());
  TEST_ASSERT_EQUAL_UINT32(20, a.retry_after);

  // Refused attempts do not count: the oldest still leaves on time.
  to_time(rig, t0 + 60 * kSec - 1);
  a = good_setup(rig);
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  TEST_ASSERT_EQUAL_UINT32(1, a.retry_after);
  to_time(rig, t0 + 60 * kSec);
  TEST_ASSERT_EQUAL_UINT16(202, good_setup(rig).status);
  a = good_setup(rig);  // rolling: the next one frees at t0 + 70 s
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  TEST_ASSERT_EQUAL_UINT32(10, a.retry_after);
  to_time(rig, t0 + 70 * kSec);
  TEST_ASSERT_EQUAL_UINT16(202, good_setup(rig).status);
}

void test_setup_allows_five_attempts_per_rolling_minute() {
  run_rolling_window(0);
}

void test_setup_rate_limit_across_clock_boundaries() {
  run_rolling_window((1ull << 32) * 1000ull - 130 * kSec);
  run_rolling_window((1ull << 63) - 130 * kSec);
}

void test_setup_limit_counts_failures_and_costs_nothing_when_hit() {
  Rig rig(false);
  open_setup(rig);
  const char* bad[] = {"nonsense", "{}", "[]", "{\"ssid\":\"x\"}", "{\"ssid\":1}"};
  for (const char* b : bad) {
    TEST_ASSERT_EQUAL_UINT16(400, do_setup(rig, b).status);
  }
  const Reply a = do_setup(rig, setup_body("x", "abcdefgh", "good admin pw"));
  TEST_ASSERT_EQUAL_UINT16(429, a.status);
  TEST_ASSERT_EQUAL_UINT32(60, a.retry_after);
  TEST_ASSERT_EQUAL_INT(0, rig.crypto.pbkdf2_calls);
  TEST_ASSERT_TRUE(rig.untouched());
}

void test_setup_refused_by_the_router_does_not_use_up_attempts() {
  Rig rig;
  for (int i = 0; i < 10; ++i) {
    rig.setup.active = false;
    TEST_ASSERT_EQUAL_UINT16(403, good_setup(rig).status);
    open_setup(rig);
    TEST_ASSERT_EQUAL_UINT16(403, rig.send(post("/api/setup", kGoodSetup)).status);
    TEST_ASSERT_EQUAL_UINT16(403, rig.send(post("/api/setup", kGoodSetup).ap().no_csrf()).status);
  }
  TEST_ASSERT_EQUAL_UINT16(202, good_setup(rig).status);
}

void test_setup_limit_is_independent_of_the_source_address() {
  Rig rig;
  open_setup(rig);
  for (int i = 0; i < 5; ++i) {
    const std::string peer = "192.168.4." + std::to_string(2 + i);
    TEST_ASSERT_EQUAL_UINT16(
        202, rig.send(post("/api/setup", kGoodSetup).ap().from(peer)).status);
  }
  TEST_ASSERT_EQUAL_UINT16(
      429, rig.send(post("/api/setup", kGoodSetup).ap().from("192.168.4.9")).status);
}

// --- audit lines -----------------------------------------------------------

// A line must reach /api/log unmasked.
void check_unredacted(const std::string& line) {
  std::string copy = line;
  logbus::redact(copy.data(), copy.size());
  EQ_STR(line, copy);
}

std::string last_line(const Rig& rig) {
  return rig.log.entries.empty() ? "" : rig.log.entries.back().text;
}

void test_setup_attempts_are_logged_with_source_and_outcome() {
  Rig rig(false);
  open_setup(rig);
  rig.secrets.push_back("my-wifi-psk");
  rig.secrets.push_back("first admin pw");
  do_setup(rig, setup_body("Home", "my-wifi-psk"));
  EQ_STR("setup refused: invalid admin_password from 192.168.4.2", last_line(rig));
  TEST_ASSERT_TRUE(rig.log.entries.back().level == api::LogLevel::Warn);
  check_unredacted(last_line(rig));
  rig.clock.advance_us(5 * kSec);
  do_setup(rig, setup_body("Home", "short", "first admin pw"));
  EQ_STR("setup refused: length psk from 192.168.4.2", last_line(rig));
  check_unredacted(last_line(rig));
  rig.send(post("/api/setup", setup_body("Home", "my-wifi-psk", "first admin pw"))
               .ap().from("fe80:0:0:0:1:2:3:4"));
  EQ_STR("setup accepted from fe80:0:0:0:1:2:3:4", last_line(rig));
  TEST_ASSERT_TRUE(rig.log.entries.back().level == api::LogLevel::Info);
  check_unredacted(last_line(rig));
  TEST_ASSERT_EQUAL_UINT(3, rig.log.entries.size());
}

void test_setup_refusals_from_router_and_limiter_are_logged() {
  Rig rig;
  rig.send(post("/api/setup", kGoodSetup).from("192.168.1.66"));
  EQ_STR("setup refused: forbidden from 192.168.1.66", last_line(rig));
  open_setup(rig);
  rig.clock.advance_us(5 * kSec);
  rig.send(post("/api/setup", kGoodSetup).ap().no_csrf().from(""));
  EQ_STR("setup refused: csrf from unknown", last_line(rig));
  for (int i = 0; i < 5; ++i) good_setup(rig);
  rig.clock.advance_us(5 * kSec);
  TEST_ASSERT_EQUAL_UINT16(429, good_setup(rig).status);
  EQ_STR("setup refused: locked from 192.168.4.2", last_line(rig));
  check_unredacted(last_line(rig));
}

void test_refused_setup_lines_are_limited_to_one_per_five_seconds() {
  Rig rig;  // closed: every attempt is refused
  for (int i = 0; i < 100; ++i) good_setup(rig);
  TEST_ASSERT_EQUAL_UINT(1, rig.log.entries.size());
  rig.clock.advance_us(5 * kSec - 1);
  good_setup(rig);
  TEST_ASSERT_EQUAL_UINT(1, rig.log.entries.size());
  rig.clock.advance_us(1);
  good_setup(rig);
  good_setup(rig);
  TEST_ASSERT_EQUAL_UINT(2, rig.log.entries.size());
}

void test_accepted_setup_lines_are_never_suppressed() {
  Rig rig;
  good_setup(rig);  // refused: starts the 5 s gap
  open_setup(rig);
  good_setup(rig);
  good_setup(rig);
  TEST_ASSERT_EQUAL_UINT(3, rig.log.entries.size());
  EQ_STR("setup accepted from 192.168.4.2", last_line(rig));
}

void test_other_requests_are_not_logged_as_setup_attempts() {
  Rig rig;
  open_setup(rig);
  rig.send(get("/api/setup").ap());        // 405
  rig.send(post("/api/setup/", "{}").ap());  // 404
  scan(rig);
  rig.send(get("/api/hello"));
  TEST_ASSERT_EQUAL_UINT(0, rig.log.entries.size());
}

void test_limiter_and_throttle_primitives() {
  api::SetupLimiter lim;
  for (int i = 0; i < 5; ++i) TEST_ASSERT_EQUAL_UINT32(0, lim.acquire(~0ull - 10));
  TEST_ASSERT_EQUAL_UINT32(60, lim.acquire(~0ull - 10));
  TEST_ASSERT_EQUAL_UINT32(60, lim.acquire(5));  // wrapped: 16 us later
  TEST_ASSERT_EQUAL_UINT32(0, lim.acquire(60 * kSec));
  lim.clear();
  for (int i = 0; i < 5; ++i) TEST_ASSERT_EQUAL_UINT32(0, lim.acquire(0));
  TEST_ASSERT_EQUAL_UINT32(60, lim.acquire(1));
  api::LineThrottle t;
  TEST_ASSERT_TRUE(t.allow(~0ull));
  TEST_ASSERT_FALSE(t.allow(5 * kSec - 2));
  TEST_ASSERT_TRUE(t.allow(5 * kSec - 1));
}

}  // namespace

void run_setup_tests() {
  RUN_TEST(test_scan_starts_one_scan_and_lists_results);
  RUN_TEST(test_scan_is_rate_limited_to_one_start_per_five_seconds);
  RUN_TEST(test_a_running_scan_is_not_restarted);
  RUN_TEST(test_scan_driver_refusal_is_503_and_retryable);
  RUN_TEST(test_scan_caps_at_20_and_escapes_ssids);
  RUN_TEST(test_scan_drops_unusable_ssids_and_keeps_markup_inert);
  RUN_TEST(test_scan_and_setup_open_only_in_setup_mode_on_the_ap);
  RUN_TEST(test_first_boot_setup_stores_wifi_and_admin_password);
  RUN_TEST(test_setup_with_open_network);
  RUN_TEST(test_setup_without_admin_password_when_one_exists);
  RUN_TEST(test_setup_cannot_replace_an_existing_admin_password);
  RUN_TEST(test_first_boot_needs_an_admin_password);
  RUN_TEST(test_setup_validation_stores_nothing);
  RUN_TEST(test_setup_psk_boundaries);
  RUN_TEST(test_setup_and_net_config_report_a_psk_alike);
  RUN_TEST(test_setup_store_failure_does_not_tell_net);
  RUN_TEST(test_setup_is_closed_outside_setup_mode_on_the_ap);
  RUN_TEST(test_setup_closes_the_moment_setup_mode_ends);
  RUN_TEST(test_setup_needs_the_csrf_header);
  RUN_TEST(test_setup_allows_five_attempts_per_rolling_minute);
  RUN_TEST(test_setup_rate_limit_across_clock_boundaries);
  RUN_TEST(test_setup_limit_counts_failures_and_costs_nothing_when_hit);
  RUN_TEST(test_setup_refused_by_the_router_does_not_use_up_attempts);
  RUN_TEST(test_setup_limit_is_independent_of_the_source_address);
  RUN_TEST(test_setup_attempts_are_logged_with_source_and_outcome);
  RUN_TEST(test_setup_refusals_from_router_and_limiter_are_logged);
  RUN_TEST(test_refused_setup_lines_are_limited_to_one_per_five_seconds);
  RUN_TEST(test_accepted_setup_lines_are_never_suppressed);
  RUN_TEST(test_other_requests_are_not_logged_as_setup_attempts);
  RUN_TEST(test_limiter_and_throttle_primitives);
}
