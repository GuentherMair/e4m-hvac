#include <unity.h>

#include <string>

#include "api_rig.hpp"
#include "api_suites.hpp"
#include "system_fake_ports.hpp"

using namespace apitest;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

Reply log_get(Rig& rig, const std::string& query = "") {
  return rig.send(get("/api/log", query).session(rig.new_session()));
}

// --- log -------------------------------------------------------------------

void test_log_empty_ring() {
  Rig rig;
  const Reply a = log_get(rig);
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR("{\"seq\":0,\"lines\":[]}", a.body);
}

void test_log_returns_lines_oldest_first() {
  Rig rig;
  rig.logs.add("boot", api::LogLevel::Info, 1500);
  rig.logs.add("wifi \"up\"", api::LogLevel::Warn, 2000);
  rig.logs.add("bad", api::LogLevel::Error, 3999);
  rig.logs.add("trace", api::LogLevel::Debug, 4000);
  const Reply a = log_get(rig);
  EQ_STR("{\"seq\":4,\"lines\":[{\"n\":1,\"t\":1,\"l\":\"info\",\"m\":\"boot\"},"
         "{\"n\":2,\"t\":2,\"l\":\"warn\",\"m\":\"wifi \\\"up\\\"\"},"
         "{\"n\":3,\"t\":3,\"l\":\"error\",\"m\":\"bad\"},"
         "{\"n\":4,\"t\":4,\"l\":\"debug\",\"m\":\"trace\"}]}",
         a.body);
}

void test_log_since_cursor() {
  Rig rig;
  for (int i = 0; i < 5; ++i) rig.logs.add("line" + std::to_string(i));
  Reply a = log_get(rig, "since=3");
  json::Document d;
  TEST_ASSERT_TRUE(d.parse(a.body).ok());
  TEST_ASSERT_EQUAL_UINT(2, d.root().get("lines").size());
  TEST_ASSERT_EQUAL_INT64(4, d.root().get("lines").at(0).get("n").as_int64().value());
  TEST_ASSERT_EQUAL_INT64(5, d.root().get("seq").as_int64().value());
  // Caught up: no lines, the cursor stays at the newest.
  a = log_get(rig, "since=5");
  EQ_STR("{\"seq\":5,\"lines\":[]}", a.body);
  a = log_get(rig, "since=0");
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  // After a restart the ring counts from 1 again: a stale cursor resets.
  a = log_get(rig, "since=4000000000");
  TEST_ASSERT_TRUE(d.parse(a.body).ok());
  TEST_ASSERT_EQUAL_UINT(5, d.root().get("lines").size());
  a = log_get(rig, "since=100");
  TEST_ASSERT_TRUE(d.parse(a.body).ok());
  TEST_ASSERT_EQUAL_UINT(5, d.root().get("lines").size());
  // Unrelated parameters are ignored.
  a = log_get(rig, "foo=1&since=4&bar");
  TEST_ASSERT_TRUE(d.parse(a.body).ok());
  TEST_ASSERT_EQUAL_UINT(1, d.root().get("lines").size());
}

void test_log_bad_queries() {
  const char* bad[] = {"since=abc",  "since=-1",       "since=",
                       "since",      "since=1.5",      "since=4294967296",
                       "since=1&since=2", "since=%31", "since=0x1",
                       "since=99999999999999999999"};
  for (const char* q : bad) {
    Rig rig;
    const Reply a = log_get(rig, q);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, q);
    EQ_STR("format", a.err());
    EQ_STR("since", a.field());
  }
  Rig rig;
  const Reply a = log_get(rig, std::string(200, 'x'));
  TEST_ASSERT_EQUAL_UINT16(400, a.status);
  EQ_STR("length", a.err());
}

void test_log_text_is_escaped() {
  Rig rig;
  rig.logs.add("a\nb\tc\"d\\e\x01<script>");
  const Reply a = log_get(rig);
  TEST_ASSERT_TRUE(a.parses());
  TEST_ASSERT_NULL(strchr(a.body.c_str(), '\n'));
  json::Document d;
  TEST_ASSERT_TRUE(d.parse(a.body).ok());
  char buf[64];
  d.root().get("lines").at(0).get("m").unescape(buf, sizeof buf);
  EQ_STR("a\nb\tc\"d\\e\x01<script>", buf);
}

void test_log_chunks_resume_without_loss_or_duplicates() {
  for (const char* kind : {"plain", "worst"}) {
    Rig rig;
    const bool worst = kind[0] == 'w';
    for (int i = 0; i < 60; ++i) {
      rig.logs.add(worst ? std::string(160, '\x01')
                         : std::string(160, char('a' + i % 26)));
    }
    uint32_t since = 0;
    uint32_t expect = 1;
    int rounds = 0;
    while (since < 60 && rounds++ < 100) {
      const Reply a = log_get(rig, "since=" + std::to_string(since));
      TEST_ASSERT_EQUAL_UINT16(200, a.status);
      TEST_ASSERT_TRUE(a.body.size() < api::kResponseBodyMax);
      json::BasicDocument<256> d;
      TEST_ASSERT_TRUE(d.parse(a.body, json::ParseLimits{256, 6, 4096}).ok());
      const size_t n = d.root().get("lines").size();
      TEST_ASSERT_TRUE_MESSAGE(n >= 1, kind);  // always makes progress
      for (size_t i = 0; i < n; ++i) {
        TEST_ASSERT_EQUAL_INT64(expect++,
                                d.root().get("lines").at(i).get("n").as_int64().value());
      }
      const uint32_t seq = uint32_t(d.root().get("seq").as_int64().value());
      TEST_ASSERT_EQUAL_UINT32(expect - 1, seq);
      since = seq;
    }
    TEST_ASSERT_EQUAL_UINT32(61, expect);
  }
}

void test_log_needs_a_session() {
  Rig rig;
  rig.logs.add("secret-ish line");
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(get("/api/log")).status);
  TEST_ASSERT_EQUAL_UINT16(405, rig.send(post("/api/log").session(rig.new_session())).status);
}

// --- debug -----------------------------------------------------------------

Reply debug_put(Rig& rig, const std::string& body) {
  return rig.send(put("/api/debug", body).session(rig.new_session()));
}

void test_debug_reads_without_changing() {
  Rig rig;
  const Reply a = debug_put(rig, "{}");
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR("{\"mqtt_log\":false,\"packets\":false,\"log_level\":\"info\"}", a.body);
  TEST_ASSERT_EQUAL_UINT(0, rig.debug.apply_calls);
  debug_put(rig, "{\"unknown\":1}");
  TEST_ASSERT_EQUAL_UINT(0, rig.debug.apply_calls);
}

void test_debug_toggles_are_runtime_only() {
  Rig rig;
  Reply a = debug_put(rig, "{\"mqtt_log\":true}");
  EQ_STR("{\"mqtt_log\":true,\"packets\":false,\"log_level\":\"info\"}", a.body);
  a = debug_put(rig, "{\"packets\":true,\"log_level\":\"DEBUG\"}");
  EQ_STR("{\"mqtt_log\":true,\"packets\":true,\"log_level\":\"debug\"}", a.body);
  a = debug_put(rig, "{\"mqtt_log\":false,\"log_level\":\"Error\"}");
  EQ_STR("{\"mqtt_log\":false,\"packets\":true,\"log_level\":\"error\"}", a.body);
  for (const char* lv : {"error", "warn", "info", "debug"}) {
    a = debug_put(rig, std::string("{\"log_level\":\"") + lv + "\"}");
    TEST_ASSERT_EQUAL_UINT16(200, a.status);
  }
  // Nothing was persisted.
  TEST_ASSERT_EQUAL_UINT(0, rig.changes.count());
  TEST_ASSERT_EQUAL_UINT(rig.store_writes_base, rig.store.writes());
}

void test_debug_invalid_values_apply_nothing() {
  struct C {
    const char* body;
    const char* code;
    const char* field;
  };
  const C cases[] = {
      {"{\"mqtt_log\":1}", "invalid", "mqtt_log"},
      {"{\"mqtt_log\":\"true\"}", "invalid", "mqtt_log"},
      {"{\"packets\":null}", "invalid", "packets"},
      {"{\"log_level\":\"trace\"}", "invalid", "log_level"},
      {"{\"log_level\":\"\"}", "invalid", "log_level"},
      {"{\"log_level\":3}", "invalid", "log_level"},
      {"{\"log_level\":\"info \"}", "invalid", "log_level"},
      {"{\"log_level\":\"informational\"}", "invalid", "log_level"},
      {"{\"mqtt_log\":true,\"log_level\":\"loud\"}", "invalid", "log_level"},
      {"{\"packets\":true,\"mqtt_log\":2}", "invalid", "mqtt_log"},
      {"[]", "invalid", ""},
      {"{\"packets\":true,\"packets\":false}", "json", ""},
  };
  for (const C& c : cases) {
    Rig rig;
    const Reply a = debug_put(rig, c.body);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, c.body);
    EQ_STR(c.code, a.err());
    if (c.field[0] != '\0') EQ_STR(c.field, a.field());
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.debug.apply_calls, c.body);
    TEST_ASSERT_FALSE(rig.debug.current.mqtt_log || rig.debug.current.packets);
  }
}

void test_debug_needs_session_and_csrf() {
  Rig rig;
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(put("/api/debug", "{\"packets\":true}")).status);
  TEST_ASSERT_EQUAL_UINT16(
      403, rig.send(put("/api/debug", "{\"packets\":true}")
                        .session(rig.new_session())
                        .no_csrf())
               .status);
  TEST_ASSERT_EQUAL_UINT(0, rig.debug.apply_calls);
}

// --- reboot and factory reset ---------------------------------------------

void test_reboot_replies_first_then_restarts() {
  Rig rig;
  fakes::SystemFakePorts ports;
  const Reply a = rig.send(post("/api/reboot").session(rig.new_session()));
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  EQ_STR("{\"ok\":true}", a.body);
  TEST_ASSERT_EQUAL_UINT(1, rig.system.reboot_calls);
  TEST_ASSERT_TRUE(rig.system.last_reason == RebootReason::User);
  TEST_ASSERT_TRUE(rig.system.last_delay_us >= 500'000);
  TEST_ASSERT_TRUE(rig.system.coordinator.pending());
  // Not before the reply had time to leave, then exactly once.
  TEST_ASSERT_FALSE(rig.system.coordinator.dispatch(rig.clock.now_us(), ports, ports));
  TEST_ASSERT_EQUAL_UINT(0, ports.log.size());
  rig.clock.advance_us(rig.system.last_delay_us);
  TEST_ASSERT_TRUE(rig.system.coordinator.dispatch(rig.clock.now_us(), ports, ports));
  TEST_ASSERT_EQUAL_UINT(1, ports.count(fakes::SystemFakePorts::Call::Restart));
  TEST_ASSERT_EQUAL_UINT(0, ports.count(fakes::SystemFakePorts::Call::Erase));
}

void test_repeated_reboot_requests_coalesce() {
  Rig rig;
  fakes::SystemFakePorts ports;
  const std::string tok = rig.new_session();
  for (int i = 0; i < 5; ++i) {
    TEST_ASSERT_EQUAL_UINT16(202, rig.send(post("/api/reboot").session(tok)).status);
  }
  rig.clock.advance_us(kSec);
  rig.system.coordinator.dispatch(rig.clock.now_us(), ports, ports);
  TEST_ASSERT_EQUAL_UINT(1, ports.count(fakes::SystemFakePorts::Call::Restart));
}

void test_legacy_get_reboot_and_reset_do_nothing() {
  Rig rig;
  const std::string tok = rig.new_session();
  for (const char* p : {"/api/reboot", "/api/factory-reset", "/reboot",
                        "/reset", "/api/restart"}) {
    for (bool authed : {false, true}) {
      Req r = get(p);
      if (authed) r.session(tok);
      const Reply a = rig.send(r);
      TEST_ASSERT_TRUE_MESSAGE(a.status == 405 || a.status == 404 ||
                                   a.out.action == api::Action::Asset,
                               p);
    }
  }
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
}

void test_reboot_needs_session_and_csrf() {
  Rig rig;
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(post("/api/reboot")).status);
  TEST_ASSERT_EQUAL_UINT16(
      403, rig.send(post("/api/reboot").session(rig.new_session()).no_csrf()).status);
  // A setup AP client without a session cannot reboot either.
  rig.setup.active = true;
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(post("/api/reboot").ap()).status);
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
}

void test_factory_reset_erases_then_reboots() {
  Rig rig;
  fakes::SystemFakePorts ports;
  const Reply a = rig.send(post("/api/factory-reset", "{\"confirm\":\"reset\"}")
                               .session(rig.new_session()));
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  EQ_STR("{\"ok\":true}", a.body);
  TEST_ASSERT_EQUAL_UINT(1, rig.system.reset_calls);
  TEST_ASSERT_TRUE(rig.log.contains("factory reset"));
  // Nothing is erased inside the request; the coordinator does it later.
  TEST_ASSERT_EQUAL_UINT(0, rig.store.erases());
  rig.clock.advance_us(kSec);
  rig.system.coordinator.dispatch(rig.clock.now_us(), ports, ports);
  TEST_ASSERT_EQUAL_UINT(2, ports.log.size());
  TEST_ASSERT_TRUE(ports.log[0].call == fakes::SystemFakePorts::Call::Erase);
  TEST_ASSERT_TRUE(ports.log[1].call == fakes::SystemFakePorts::Call::Restart);
}

void test_factory_reset_needs_the_exact_confirmation() {
  const char* bad[] = {"{}",
                       "{\"confirm\":\"\"}",
                       "{\"confirm\":\"RESET\"}",
                       "{\"confirm\":\"reset \"}",
                       "{\"confirm\":\" reset\"}",
                       "{\"confirm\":\"resett\"}",
                       "{\"confirm\":\"res\\u0065t\\u0000\"}",
                       "{\"confirm\":true}",
                       "{\"confirm\":1}",
                       "{\"confirm\":null}",
                       "{\"confirm\":[\"reset\"]}",
                       "{\"confirmation\":\"reset\"}",
                       "\"reset\"",
                       "[]"};
  for (const char* b : bad) {
    Rig rig;
    const Reply a =
        rig.send(post("/api/factory-reset", b).session(rig.new_session()));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, b);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.system.calls(), b);
  }
  // Escapes decode to the same word.
  Rig rig;
  TEST_ASSERT_EQUAL_UINT16(
      202, rig.send(post("/api/factory-reset", "{\"confirm\":\"r\\u0065set\"}")
                        .session(rig.new_session()))
               .status);
}

void test_factory_reset_needs_session_and_csrf() {
  Rig rig;
  const std::string body = "{\"confirm\":\"reset\"}";
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(post("/api/factory-reset", body)).status);
  TEST_ASSERT_EQUAL_UINT16(
      403, rig.send(post("/api/factory-reset", body).session(rig.new_session()).no_csrf()).status);
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
}

// --- event stream route ----------------------------------------------------

void test_events_route_is_reported_to_the_glue() {
  Rig rig;
  Reply a = rig.send(get("/api/events"));
  TEST_ASSERT_EQUAL_UINT16(401, a.status);
  TEST_ASSERT_TRUE(a.out.action == api::Action::Respond);
  a = rig.send(get("/api/events").session(rig.new_session()));
  TEST_ASSERT_TRUE(a.out.action == api::Action::EventStream);
  TEST_ASSERT_EQUAL_UINT16(0, a.status);
  // EventSource cannot send X-E4M: a GET needs none.
  a = rig.send(get("/api/events").session(rig.new_session()).no_csrf());
  TEST_ASSERT_TRUE(a.out.action == api::Action::EventStream);
  // Not available through the setup window.
  rig.setup.active = true;
  a = rig.send(get("/api/events").ap());
  TEST_ASSERT_EQUAL_UINT16(401, a.status);
}

}  // namespace

void run_system_tests() {
  RUN_TEST(test_log_empty_ring);
  RUN_TEST(test_log_returns_lines_oldest_first);
  RUN_TEST(test_log_since_cursor);
  RUN_TEST(test_log_bad_queries);
  RUN_TEST(test_log_text_is_escaped);
  RUN_TEST(test_log_chunks_resume_without_loss_or_duplicates);
  RUN_TEST(test_log_needs_a_session);
  RUN_TEST(test_debug_reads_without_changing);
  RUN_TEST(test_debug_toggles_are_runtime_only);
  RUN_TEST(test_debug_invalid_values_apply_nothing);
  RUN_TEST(test_debug_needs_session_and_csrf);
  RUN_TEST(test_reboot_replies_first_then_restarts);
  RUN_TEST(test_repeated_reboot_requests_coalesce);
  RUN_TEST(test_legacy_get_reboot_and_reset_do_nothing);
  RUN_TEST(test_reboot_needs_session_and_csrf);
  RUN_TEST(test_factory_reset_erases_then_reboots);
  RUN_TEST(test_factory_reset_needs_the_exact_confirmation);
  RUN_TEST(test_factory_reset_needs_session_and_csrf);
  RUN_TEST(test_events_route_is_reported_to_the_glue);
}
