#include <unity.h>

#include <string>

#include "api_rig.hpp"
#include "api_suites.hpp"
#include "e4m/tokens.hpp"

using namespace apitest;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

Reply hvac(Rig& rig, const std::string& body) {
  return rig.send(post("/api/hvac", body).session(rig.new_session()));
}

void test_full_patch_is_accepted_and_emitted() {
  Rig rig;
  rig.state.snap.limits.step = 0.5f;
  const Reply a = hvac(rig,
                       "{\"power\":\"on\",\"mode\":\"heat\",\"setpoint\":21.5,"
                       "\"fan\":\"3\",\"vane\":\"swing\",\"wide_vane\":\"rr\"}");
  TEST_ASSERT_EQUAL_UINT16(202, a.status);
  EQ_STR("{\"id\":42}", a.body);
  TEST_ASSERT_TRUE(a.ctype == api::ContentType::Json);
  TEST_ASSERT_EQUAL_UINT(1, rig.commands.hvac.size());
  const HvacSetCmd& c = rig.commands.hvac[0];
  TEST_ASSERT_EQUAL_UINT32(42, c.cmd_id);
  TEST_ASSERT_TRUE(c.origin == CmdOrigin::Rest);
  TEST_ASSERT_TRUE(*c.patch.power == Power::On);
  TEST_ASSERT_TRUE(*c.patch.mode == Mode::Heat);
  TEST_ASSERT_EQUAL_FLOAT(21.5f, *c.patch.setpoint_c);
  TEST_ASSERT_TRUE(*c.patch.fan == Fan::L3);
  TEST_ASSERT_TRUE(*c.patch.vane == Vane::Swing);
  TEST_ASSERT_TRUE(*c.patch.wide_vane == WideVane::RR);
}

void test_partial_patch_leaves_other_fields_absent() {
  Rig rig;
  TEST_ASSERT_EQUAL_UINT16(202, hvac(rig, "{\"fan\":\"quiet\"}").status);
  const SettingsPatch& p = rig.commands.hvac[0].patch;
  TEST_ASSERT_TRUE(p.fan.has_value());
  TEST_ASSERT_FALSE(p.power || p.mode || p.setpoint_c || p.vane || p.wide_vane);
}

void test_ids_increase_per_command() {
  Rig rig;
  EQ_STR("{\"id\":42}", hvac(rig, "{\"power\":\"on\"}").body);
  EQ_STR("{\"id\":43}", hvac(rig, "{\"power\":\"off\"}").body);
  // A rejected request does not burn an id.
  TEST_ASSERT_EQUAL_UINT16(400, hvac(rig, "{\"power\":\"maybe\"}").status);
  EQ_STR("{\"id\":44}", hvac(rig, "{\"power\":\"on\"}").body);
}

void test_every_token_is_accepted_in_any_case() {
  struct C {
    const char* key;
    const char* tokens[8];
  };
  const C cases[] = {
      {"power", {"on", "off", "ON", "Off", nullptr}},
      {"mode", {"auto", "cool", "dry", "fan", "heat", "COOL", "Heat", nullptr}},
      {"fan", {"auto", "quiet", "1", "2", "3", "4", "QUIET", nullptr}},
      {"vane", {"auto", "1", "2", "3", "4", "5", "swing", "SWING"}},
      {"wide_vane", {"ll", "l", "c", "r", "rr", "split", "swing", "Split"}},
  };
  for (const C& c : cases) {
    for (const char* t : c.tokens) {
      if (t == nullptr) break;
      Rig rig;
      const std::string body = std::string("{\"") + c.key + "\":\"" + t + "\"}";
      TEST_ASSERT_EQUAL_UINT16_MESSAGE(202, hvac(rig, body).status, body.c_str());
      TEST_ASSERT_EQUAL_UINT(1, rig.commands.hvac.size());
    }
  }
}

struct BadCase {
  const char* body;
  const char* code;
  const char* field;
};

void test_whole_body_rejected_on_any_invalid_value() {
  const BadCase cases[] = {
      // valid fields next to one bad value: nothing is emitted
      {"{\"power\":\"on\",\"mode\":\"turbo\"}", "invalid", "mode"},
      {"{\"power\":\"on\",\"mode\":1}", "invalid", "mode"},
      {"{\"power\":\"maybe\"}", "invalid", "power"},
      {"{\"power\":true}", "invalid", "power"},
      {"{\"power\":1}", "invalid", "power"},
      {"{\"power\":null}", "invalid", "power"},
      {"{\"power\":[\"on\"]}", "invalid", "power"},
      {"{\"power\":{\"a\":1}}", "invalid", "power"},
      {"{\"power\":\"\"}", "invalid", "power"},
      {"{\"power\":\" on\"}", "invalid", "power"},
      {"{\"power\":\"on \"}", "invalid", "power"},
      {"{\"power\":\"on\\u0000\"}", "invalid", "power"},
      {"{\"power\":\"o\\u0000n\"}", "invalid", "power"},
      {"{\"power\":\"o\\nn\"}", "invalid", "power"},
      {"{\"fan\":2}", "invalid", "fan"},
      {"{\"fan\":\"5\"}", "invalid", "fan"},
      {"{\"fan\":\"0\"}", "invalid", "fan"},
      {"{\"fan\":\"01\"}", "invalid", "fan"},
      {"{\"vane\":\"0\"}", "invalid", "vane"},
      {"{\"vane\":\"6\"}", "invalid", "vane"},
      {"{\"wide_vane\":\"<<\"}", "invalid", "wide_vane"},
      {"{\"wide_vane\":\"x\"}", "invalid", "wide_vane"},
      {"{\"mode\":\"heat \"}", "invalid", "mode"},
      {"{\"mode\":\"\\u0068eat\\u0000\"}", "invalid", "mode"},
      {"{\"mode\":\"" "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" "\"}",
       "invalid", "mode"},
      {"{\"setpoint\":\"22\"}", "invalid", "setpoint"},
      {"{\"setpoint\":null}", "invalid", "setpoint"},
      {"{\"setpoint\":true}", "invalid", "setpoint"},
      {"{\"setpoint\":[22]}", "invalid", "setpoint"},
      // numbers outside what the unit accepts
      {"{\"setpoint\":15}", "range", "setpoint"},
      {"{\"setpoint\":15.5}", "range", "setpoint"},
      {"{\"setpoint\":31.5}", "range", "setpoint"},
      {"{\"setpoint\":32}", "range", "setpoint"},
      {"{\"setpoint\":-1}", "range", "setpoint"},
      {"{\"setpoint\":0}", "range", "setpoint"},
      {"{\"setpoint\":22.5}", "range", "setpoint"},  // off the 1 degree grid
      {"{\"setpoint\":22.1}", "range", "setpoint"},
      {"{\"setpoint\":1e30}", "range", "setpoint"},
      {"{\"setpoint\":-1e30}", "range", "setpoint"},
      {"{\"setpoint\":1e39}", "range", "setpoint"},
      {"{\"setpoint\":1e999}", "range", "setpoint"},
      {"{\"setpoint\":-1e999}", "range", "setpoint"},
      {"{\"setpoint\":99999999999999999999999999999}", "range", "setpoint"},
      {"{\"setpoint\":4294967318}", "range", "setpoint"},  // 2^32 + 22
      {"{\"setpoint\":4.294967318e9}", "range", "setpoint"},
      // structure
      {"{}", "invalid", ""},
      {"{\"unknown\":1}", "invalid", ""},
      {"[]", "invalid", ""},
      {"\"on\"", "invalid", ""},
      {"null", "invalid", ""},
      {"{\"power\":\"on\",\"power\":\"off\"}", "json", ""},
      {"{\"power\":\"on\"", "json", ""},
      {"{\"power\":\"on\"}x", "json", ""},
      {"{\"power\":\"on\",}", "json", ""},
      {"{'power':'on'}", "json", ""},
      {"{\"power\":\"on\"} {\"power\":\"off\"}", "json", ""},
      {"\xEF\xBB\xBF{\"power\":\"on\"}", "json", ""},
      {"{\"power\":\"\xff\"}", "json", ""},
      {"{\"power\":\"o\tn\"}", "json", ""},
      {"{\"setpoint\":01}", "json", ""},
      {"{\"setpoint\":NaN}", "json", ""},
      {"{\"setpoint\":Infinity}", "json", ""},
      {"{\"setpoint\":+22}", "json", ""},
      {"{\"setpoint\":.5}", "json", ""},
      {"{\"setpoint\":22.}", "json", ""},
  };
  for (const BadCase& c : cases) {
    Rig rig;
    const Reply a = hvac(rig, c.body);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, c.body);
    EQ_STR(c.code, a.err());
    if (c.field[0] != '\0') EQ_STR(c.field, a.field());
    TEST_ASSERT_TRUE_MESSAGE(a.parses(), c.body);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.commands.total(), c.body);
  }
}

void test_unknown_keys_are_ignored_next_to_valid_ones() {
  Rig rig;
  TEST_ASSERT_EQUAL_UINT16(
      202, hvac(rig, "{\"power\":\"on\",\"extra\":{\"x\":[1,2]},\"isee\":true}").status);
  TEST_ASSERT_TRUE(rig.commands.hvac[0].patch.power.has_value());
}

void test_setpoint_boundaries_follow_the_limits() {
  struct C {
    float step;
    uint8_t lo, hi;
    const char* sp;
    bool ok;
  };
  const C cases[] = {
      {1.0f, 16, 31, "15.9", false}, {1.0f, 16, 31, "16", true},
      {1.0f, 16, 31, "16.0", true},  {1.0f, 16, 31, "31", true},
      {1.0f, 16, 31, "31.1", false}, {1.0f, 18, 24, "17", false},
      {1.0f, 18, 24, "18", true},    {1.0f, 18, 24, "24", true},
      {1.0f, 18, 24, "25", false},   {0.5f, 16, 31, "22.5", true},
      {0.5f, 16, 31, "22.25", false}, {0.5f, 16, 31, "15.5", false},
      {0.5f, 16, 31, "16", true},    {0.5f, 16, 31, "31", true},
      {0.5f, 16, 31, "31.5", false}, {0.5f, 16, 30, "30.5", false},
      {1.0f, 16, 31, "2.2e1", true}, {1.0f, 16, 31, "-0", false},
  };
  for (const C& c : cases) {
    Rig rig;
    rig.state.snap.limits = Limits{c.lo, c.hi, c.step, true, false};
    const std::string body = std::string("{\"setpoint\":") + c.sp + "}";
    const Reply a = hvac(rig, body);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.ok ? 202 : 400, a.status, body.c_str());
    TEST_ASSERT_EQUAL_UINT_MESSAGE(c.ok ? 1u : 0u, rig.commands.total(), body.c_str());
    if (!c.ok) EQ_STR("range", a.err());
  }
}

void test_broken_limits_fail_closed() {
  for (float step : {0.0f, -1.0f, 0.3f, 2.0f}) {
    Rig rig;
    rig.state.snap.limits.step = step;
    TEST_ASSERT_EQUAL_UINT16(400, hvac(rig, "{\"setpoint\":22}").status);
    TEST_ASSERT_EQUAL_UINT(0, rig.commands.total());
  }
}

void test_heat_needs_unit_support() {
  Rig rig;
  rig.state.snap.limits.heat_supported = false;
  const Reply a = hvac(rig, "{\"mode\":\"heat\"}");
  TEST_ASSERT_EQUAL_UINT16(400, a.status);
  EQ_STR("invalid", a.err());
  EQ_STR("mode", a.field());
  TEST_ASSERT_EQUAL_UINT16(202, hvac(rig, "{\"mode\":\"cool\"}").status);
  TEST_ASSERT_EQUAL_UINT(1, rig.commands.total());
}

void test_no_link_precheck_the_driver_reports_it() {
  Rig rig;
  rig.state.snap.hvac.link = false;
  TEST_ASSERT_EQUAL_UINT16(202, hvac(rig, "{\"power\":\"on\"}").status);
}

void test_command_sink_refusals() {
  Rig rig;
  rig.commands.result = api::Post::Busy;
  Reply a = hvac(rig, "{\"power\":\"on\"}");
  TEST_ASSERT_EQUAL_UINT16(409, a.status);
  EQ_STR("busy", a.err());
  rig.commands.result = api::Post::NotReady;
  a = hvac(rig, "{\"power\":\"on\"}");
  TEST_ASSERT_EQUAL_UINT16(503, a.status);
  EQ_STR("not_ready", a.err());
  TEST_ASSERT_EQUAL_UINT(0, rig.commands.total());
}

void test_hvac_requires_a_session_and_csrf_header() {
  Rig rig;
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(post("/api/hvac", "{\"power\":\"on\"}")).status);
  const std::string tok = rig.new_session();
  TEST_ASSERT_EQUAL_UINT16(
      403, rig.send(post("/api/hvac", "{\"power\":\"on\"}").session(tok).no_csrf()).status);
  TEST_ASSERT_EQUAL_UINT(0, rig.commands.total());
}

void test_remote_temp_set_and_clear() {
  Rig rig;
  const std::string tok = rig.new_session();
  Reply a = rig.send(post("/api/hvac/remote_temp", "{\"temp\":21.5}").session(tok));
  TEST_ASSERT_EQUAL_UINT16(204, a.status);
  TEST_ASSERT_TRUE(a.body.empty());
  TEST_ASSERT_EQUAL_UINT(1, rig.commands.remote.size());
  TEST_ASSERT_FALSE(rig.commands.remote[0].clear);
  TEST_ASSERT_EQUAL_FLOAT(21.5f, rig.commands.remote[0].value_c);
  TEST_ASSERT_TRUE(rig.commands.remote[0].origin == CmdOrigin::Rest);

  a = rig.send(post("/api/hvac/remote_temp", "{\"temp\":null}").session(tok));
  TEST_ASSERT_EQUAL_UINT16(204, a.status);
  TEST_ASSERT_EQUAL_UINT(2, rig.commands.remote.size());
  TEST_ASSERT_TRUE(rig.commands.remote[1].clear);
  TEST_ASSERT_TRUE(rig.commands.hvac.empty());
}

void test_remote_temp_range_boundaries() {
  struct C {
    const char* t;
    bool ok;
  };
  const C cases[] = {{"9.9", false},  {"9.5", false}, {"10", true},
                     {"10.0", true},  {"21", true},   {"41", true},
                     {"41.0", true},  {"41.1", false}, {"42", false},
                     {"-5", false},   {"0", false},   {"1e2", false},
                     {"1e30", false}, {"-1e30", false}, {"1e999", false}};
  for (const C& c : cases) {
    Rig rig;
    const std::string body = std::string("{\"temp\":") + c.t + "}";
    const Reply a = rig.send(
        post("/api/hvac/remote_temp", body).session(rig.new_session()));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.ok ? 204 : 400, a.status, body.c_str());
    if (!c.ok) {
      EQ_STR("range", a.err());
      EQ_STR("temp", a.field());
    }
    TEST_ASSERT_EQUAL_UINT_MESSAGE(c.ok ? 1u : 0u, rig.commands.total(), body.c_str());
  }
}

void test_remote_temp_bad_bodies() {
  const BadCase cases[] = {
      {"{}", "invalid", "temp"},
      {"{\"temp\":\"21.5\"}", "invalid", "temp"},
      {"{\"temp\":true}", "invalid", "temp"},
      {"{\"temp\":[21.5]}", "invalid", "temp"},
      {"{\"temp\":{}}", "invalid", "temp"},
      {"{\"other\":21.5}", "invalid", "temp"},
      {"21.5", "invalid", ""},
      {"null", "invalid", ""},
      {"{\"temp\":21.5,\"temp\":22}", "json", ""},
      {"{\"temp\":NaN}", "json", ""},
      {"{\"temp\":21.5", "json", ""},
      {"", "json", ""},
  };
  for (const BadCase& c : cases) {
    Rig rig;
    const Reply a = rig.send(
        post("/api/hvac/remote_temp", c.body).session(rig.new_session()));
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, c.body);
    EQ_STR(c.code, a.err());
    if (c.field[0] != '\0') EQ_STR(c.field, a.field());
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.commands.total(), c.body);
  }
}

void test_remote_temp_sink_refusals() {
  Rig rig;
  const std::string tok = rig.new_session();
  rig.commands.result = api::Post::Busy;
  TEST_ASSERT_EQUAL_UINT16(
      409, rig.send(post("/api/hvac/remote_temp", "{\"temp\":21}").session(tok)).status);
  rig.commands.result = api::Post::NotReady;
  TEST_ASSERT_EQUAL_UINT16(
      503, rig.send(post("/api/hvac/remote_temp", "{\"temp\":null}").session(tok)).status);
}

void test_state_route_serves_the_snapshot() {
  Rig rig;
  rig.state.snap.sys.fw = "9.9.9";
  rig.state.snap.hvac.link = true;
  const Reply a = rig.send(get("/api/state").session(rig.new_session()));
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  TEST_ASSERT_TRUE(a.ctype == api::ContentType::Json);
  TEST_ASSERT_TRUE(a.cache == api::CacheControl::NoStore);
  TEST_ASSERT_NOT_NULL(strstr(a.body.c_str(), "\"fw\":\"9.9.9\""));
  TEST_ASSERT_NOT_NULL(strstr(a.body.c_str(), "\"link\":true"));
  json::BasicDocument<160> d;
  TEST_ASSERT_TRUE(d.parse(a.body, json::ParseLimits{160, 6, 4096}).ok());
}

}  // namespace

void run_hvac_tests() {
  RUN_TEST(test_full_patch_is_accepted_and_emitted);
  RUN_TEST(test_partial_patch_leaves_other_fields_absent);
  RUN_TEST(test_ids_increase_per_command);
  RUN_TEST(test_every_token_is_accepted_in_any_case);
  RUN_TEST(test_whole_body_rejected_on_any_invalid_value);
  RUN_TEST(test_unknown_keys_are_ignored_next_to_valid_ones);
  RUN_TEST(test_setpoint_boundaries_follow_the_limits);
  RUN_TEST(test_broken_limits_fail_closed);
  RUN_TEST(test_heat_needs_unit_support);
  RUN_TEST(test_no_link_precheck_the_driver_reports_it);
  RUN_TEST(test_command_sink_refusals);
  RUN_TEST(test_hvac_requires_a_session_and_csrf_header);
  RUN_TEST(test_remote_temp_set_and_clear);
  RUN_TEST(test_remote_temp_range_boundaries);
  RUN_TEST(test_remote_temp_bad_bodies);
  RUN_TEST(test_remote_temp_sink_refusals);
  RUN_TEST(test_state_route_serves_the_snapshot);
}
