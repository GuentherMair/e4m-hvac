#include <unity.h>

#include <string>

#include "api_rig.hpp"
#include "api_suites.hpp"
#include "e4m/settings/blob.hpp"

using namespace apitest;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

Reply cfg_get(Rig& rig, const std::string& group) {
  return rig.send(get("/api/config/" + group).session(rig.new_session()));
}

Reply cfg_put(Rig& rig, const std::string& group, const std::string& body) {
  return rig.send(put("/api/config/" + group, body).session(rig.new_session()));
}

void test_unit_and_env_put() {
  Rig rig;
  Reply a = cfg_put(rig, "unit",
                    "{\"display_f\":true,\"min_c\":18,\"max_c\":26,\"step\":0.5,"
                    "\"heat_supported\":false,\"led_enabled\":false,"
                    "\"remote_temp_timeout_s\":600}");
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR("{\"display_f\":true,\"min_c\":18,\"max_c\":26,\"step\":0.5,"
         "\"heat_supported\":false,\"led_enabled\":false,"
         "\"remote_temp_timeout_s\":600}",
         a.body);
  a = cfg_put(rig, "env", "{\"temp_offset_c\":-1.5,\"altitude_m\":420}");
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR("{\"temp_offset_c\":-1.5,\"altitude_m\":420,\"vent_iaq_on\":150,"
         "\"vent_iaq_off\":100,\"vent_rh_on\":60,\"vent_rh_off\":53,"
         "\"humid_rh_on\":37,\"humid_rh_off\":44,\"demand_dwell_s\":900,"
         "\"out_src\":\"none\",\"out_topic\":\"\",\"out_url\":\"\",\"out_path\":\".temperature\",\"out_poll_min\":10,\"out_max_age_min\":120,\"wall_factor_pct\":70,\"season_on\":false,\"winter_from\":11,\"winter_to\":3,"
         "\"interval_s\":30}",
         a.body);
  TEST_ASSERT_EQUAL_UINT(1, rig.changes.count(settings::UnitCodec::kGroup));
  TEST_ASSERT_EQUAL_UINT(1, rig.changes.count(settings::EnvCodec::kGroup));
}

void test_env_demand_fields_round_trip() {
  Rig rig;
  const char* all =
      "{\"temp_offset_c\":0.0,\"altitude_m\":0,\"vent_iaq_on\":200,"
      "\"vent_iaq_off\":180,\"vent_rh_on\":70,\"vent_rh_off\":55,"
      "\"humid_rh_on\":30,\"humid_rh_off\":45,\"demand_dwell_s\":0,"
      "\"out_src\":\"none\",\"out_topic\":\"\",\"out_url\":\"\",\"out_path\":\".temperature\",\"out_poll_min\":10,\"out_max_age_min\":120,\"wall_factor_pct\":70,\"season_on\":false,\"winter_from\":11,\"winter_to\":3,"
         "\"interval_s\":30}";
  Reply a = cfg_put(rig, "env", all);
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR(all, a.body);
  EQ_STR(all, cfg_get(rig, "env").body);
  TEST_ASSERT_EQUAL_UINT16(200, rig.settings.env().vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT8(45, rig.settings.env().humid_rh_off);
  TEST_ASSERT_EQUAL_UINT16(0, rig.settings.env().demand_dwell_s);
  // A partial patch keeps the rest.
  a = cfg_put(rig, "env", "{\"demand_dwell_s\":3600}");
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  TEST_ASSERT_EQUAL_UINT16(200, rig.settings.env().vent_iaq_on);
  TEST_ASSERT_EQUAL_UINT16(3600, rig.settings.env().demand_dwell_s);
  TEST_ASSERT_EQUAL_UINT(2, rig.changes.count(settings::EnvCodec::kGroup));
}

struct Bad {
  const char* group;
  const char* body;
  uint16_t status;
  const char* code;
  const char* field;
};

void test_validation_errors_carry_code_and_field() {
  const Bad cases[] = {
      // net
      {"net", "{\"hostname\":\"\"}", 400, "invalid", "hostname"},
      {"net", "{\"hostname\":\"-bad\"}", 400, "format", "hostname"},
      {"net", "{\"hostname\":\"Has_Upper\"}", 400, "format", "hostname"},
      {"net", "{\"hostname\":\"a b\"}", 400, "format", "hostname"},
      {"net", "{\"hostname\":\"x.y\"}", 400, "format", "hostname"},
      {"net", "{\"hostname\":\"abcdefghijklmnopqrstuvwxyz0123456\"}", 400, "length", "hostname"},
      {"net", "{\"ssid\":\"abcdefghijklmnopqrstuvwxyz0123456\"}", 400, "length", "ssid"},
      {"net", "{\"ssid\":\"a\\u0001b\"}", 400, "format", "ssid"},
      {"net", "{\"ssid\":\"a\\u0000b\"}", 400, "format", "ssid"},
      {"net", "{\"psk\":\"short\"}", 400, "length", "psk"},
      {"net", "{\"psk\":\"1234567\"}", 400, "length", "psk"},
      {"net", "{\"psk\":\"a\\nbbbbbbbbbb\"}", 400, "format", "psk"},
      {"net", "{\"ntp_server\":\"bad host!\"}", 400, "format", "ntp_server"},
      {"net", "{\"hostname\":5}", 400, "invalid", "hostname"},
      {"net", "{\"ssid\":null}", 400, "invalid", "ssid"},
      {"net", "{\"psk\":false}", 400, "invalid", "psk"},
      {"net", "{\"clear_psk\":\"yes\"}", 400, "invalid", "clear_psk"},
      {"net", "{\"clear_psk\":1}", 400, "invalid", "clear_psk"},
      // a string beyond any limit (decoded)
      {"net", "{\"ssid\":\"0123456789012345678901234567890123456789012345678901"
              "2345678901234567890123456789\"}", 400, "length", "ssid"},
      // mqtt
      {"mqtt", "{\"port\":0}", 400, "range", "port"},
      {"mqtt", "{\"port\":65536}", 400, "range", "port"},
      {"mqtt", "{\"port\":-1}", 400, "range", "port"},
      {"mqtt", "{\"port\":2147483648}", 400, "range", "port"},
      {"mqtt", "{\"port\":1e10}", 400, "range", "port"},
      {"mqtt", "{\"port\":1e999}", 400, "range", "port"},
      {"mqtt", "{\"port\":99999999999999999999999}", 400, "range", "port"},
      {"mqtt", "{\"port\":18.5}", 400, "invalid", "port"},
      {"mqtt", "{\"port\":\"1883\"}", 400, "invalid", "port"},
      {"mqtt", "{\"port\":true}", 400, "invalid", "port"},
      {"mqtt", "{\"port\":null}", 400, "invalid", "port"},
      {"mqtt", "{\"host\":\"bad host\"}", 400, "format", "host"},
      {"mqtt", "{\"host\":\"0123456789012345678901234567890123456789012345678901234567890123x\"}",
       400, "length", "host"},
      {"mqtt", "{\"host\":[\"a\"]}", 400, "invalid", "host"},
      {"mqtt", "{\"user\":\"a\\u0007\"}", 400, "format", "user"},
      {"mqtt", "{\"password\":\"a\\u0007\"}", 400, "format", "password"},
      {"mqtt", "{\"base_topic\":\"a/+/b\"}", 400, "format", "base_topic"},
      {"mqtt", "{\"base_topic\":\"/a\"}", 400, "format", "base_topic"},
      {"mqtt", "{\"base_topic\":\"a#\"}", 400, "format", "base_topic"},
      {"mqtt", "{\"base_topic\":\"\"}", 400, "invalid", "base_topic"},
      {"mqtt", "{\"discovery\":\"true\"}", 400, "invalid", "discovery"},
      {"mqtt", "{\"discovery_prefix\":\"a/\"}", 400, "format", "discovery_prefix"},
      {"env", "{\"interval_s\":9}", 400, "range", "interval_s"},
      {"env", "{\"interval_s\":10}", 200, "", ""},
      {"env", "{\"interval_s\":300}", 200, "", ""},
      {"env", "{\"interval_s\":301}", 400, "range", "interval_s"},
      {"env", "{\"interval_s\":30.5}", 400, "invalid", "interval_s"},
      // unit
      {"unit", "{\"min_c\":15}", 400, "range", "min_c"},
      {"unit", "{\"min_c\":32}", 400, "range", "min_c"},
      {"unit", "{\"max_c\":15}", 400, "range", "max_c"},
      {"unit", "{\"max_c\":32}", 400, "range", "max_c"},
      {"unit", "{\"min_c\":20,\"max_c\":19}", 400, "cross", "max_c"},
      {"unit", "{\"min_c\":31}", 200, "", ""},
      {"unit", "{\"step\":0.7}", 400, "range", "step"},
      {"unit", "{\"step\":2}", 400, "range", "step"},
      {"unit", "{\"step\":0}", 400, "range", "step"},
      {"unit", "{\"step\":\"0.5\"}", 400, "invalid", "step"},
      {"unit", "{\"step\":1e39}", 400, "range", "step"},
      {"unit", "{\"remote_temp_timeout_s\":29}", 400, "range", "remote_temp_timeout_s"},
      {"unit", "{\"remote_temp_timeout_s\":30}", 200, "", ""},
      {"unit", "{\"remote_temp_timeout_s\":3600}", 200, "", ""},
      {"unit", "{\"remote_temp_timeout_s\":3601}", 400, "range", "remote_temp_timeout_s"},
      {"unit", "{\"remote_temp_timeout_s\":-1}", 400, "range", "remote_temp_timeout_s"},
      {"unit", "{\"display_f\":1}", 400, "invalid", "display_f"},
      {"unit", "{\"heat_supported\":null}", 400, "invalid", "heat_supported"},
      {"unit", "{\"led_enabled\":\"on\"}", 400, "invalid", "led_enabled"},
      // env
      {"env", "{\"temp_offset_c\":-10.1}", 400, "range", "temp_offset_c"},
      {"env", "{\"temp_offset_c\":10.1}", 400, "range", "temp_offset_c"},
      {"env", "{\"temp_offset_c\":10}", 200, "", ""},
      {"env", "{\"temp_offset_c\":-10}", 200, "", ""},
      {"env", "{\"temp_offset_c\":0.25}", 400, "format", "temp_offset_c"},
      {"env", "{\"temp_offset_c\":1e30}", 400, "range", "temp_offset_c"},
      {"env", "{\"temp_offset_c\":1e39}", 400, "range", "temp_offset_c"},
      {"env", "{\"temp_offset_c\":\"1\"}", 400, "invalid", "temp_offset_c"},
      {"env", "{\"altitude_m\":-501}", 400, "range", "altitude_m"},
      {"env", "{\"altitude_m\":-500}", 200, "", ""},
      {"env", "{\"altitude_m\":5000}", 200, "", ""},
      {"env", "{\"altitude_m\":5001}", 400, "range", "altitude_m"},
      {"env", "{\"altitude_m\":70000}", 400, "range", "altitude_m"},
      {"env", "{\"altitude_m\":1.5}", 400, "invalid", "altitude_m"},
      {"env", "{\"vent_iaq_on\":49}", 400, "range", "vent_iaq_on"},
      {"env", "{\"vent_iaq_off\":351}", 400, "range", "vent_iaq_off"},
      {"env", "{\"vent_iaq_on\":100}", 400, "cross", "vent_iaq_on"},
      {"env", "{\"vent_iaq_off\":150}", 400, "cross", "vent_iaq_off"},
      {"env", "{\"vent_rh_on\":91}", 400, "range", "vent_rh_on"},
      {"env", "{\"vent_rh_off\":65}", 400, "cross", "vent_rh_off"},
      {"env", "{\"humid_rh_on\":48}", 400, "cross", "humid_rh_on"},
      {"env", "{\"humid_rh_off\":37}", 400, "cross", "humid_rh_off"},
      {"env", "{\"humid_rh_off\":61}", 400, "range", "humid_rh_off"},
      {"env", "{\"demand_dwell_s\":3601}", 400, "range", "demand_dwell_s"},
      {"env", "{\"demand_dwell_s\":-1}", 400, "range", "demand_dwell_s"},
      {"env", "{\"demand_dwell_s\":1.5}", 400, "invalid", "demand_dwell_s"},
      {"env", "{\"vent_rh_on\":\"70\"}", 400, "invalid", "vent_rh_on"},
      {"env", "{\"altitude_m\":1,\"vent_rh_on\":50}", 400, "cross",
       "vent_rh_on"},
      {"env", "{\"vent_iaq_on\":90,\"vent_iaq_off\":80}", 200, "", ""},
      // structure
      {"net", "[]", 400, "invalid", ""},
      {"net", "1", 400, "invalid", ""},
      {"net", "null", 400, "invalid", ""},
      {"mqtt", "{\"port\":1,\"port\":2}", 400, "json", ""},
      {"unit", "{\"min_c\":", 400, "json", ""},
      {"env", "{'altitude_m':1}", 400, "json", ""},
      {"net", "{\"ssid\":\"\xc3\x28\"}", 400, "json", ""},
  };
  for (const Bad& c : cases) {
    Rig rig;
    const Reply a = cfg_put(rig, c.group, c.body);
    const std::string what = std::string(c.group) + " " + c.body;
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.status, a.status, what.c_str());
    TEST_ASSERT_TRUE_MESSAGE(a.parses(), what.c_str());
    if (c.status == 400) {
      EQ_STR(c.code, a.err());
      if (c.field[0] != '\0') EQ_STR(c.field, a.field());
      TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.changes.count(), what.c_str());
    }
  }
}

void test_env_outdoor_fields_round_trip() {
  Rig rig;
  const char* all =
      "{\"temp_offset_c\":0.0,\"altitude_m\":0,\"vent_iaq_on\":150,"
      "\"vent_iaq_off\":100,\"vent_rh_on\":60,\"vent_rh_off\":53,"
      "\"humid_rh_on\":37,\"humid_rh_off\":44,\"demand_dwell_s\":900,"
      "\"out_src\":\"rest\",\"out_topic\":\"zigbee2mqtt/Garten Sensor\","
      "\"out_url\":\"https://api.example.org/v1/forecast?current=t\","
      "\"out_path\":\".current.t\",\"out_poll_min\":15,"
      "\"out_max_age_min\":0,\"wall_factor_pct\":60,\"season_on\":true,"
      "\"winter_from\":5,\"winter_to\":9,\"interval_s\":60}";
  Reply a = cfg_put(rig, "env", all);
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR(all, a.body);
  EQ_STR(all, cfg_get(rig, "env").body);
  const settings::EnvSettings& e = rig.settings.env();
  TEST_ASSERT_TRUE(e.out_src == OutdoorSource::Rest);
  EQ_STR("https://api.example.org/v1/forecast?current=t", e.out_url.view());
  EQ_STR(".current.t", e.out_path.view());
  TEST_ASSERT_EQUAL_UINT16(15, e.out_poll_min);
  TEST_ASSERT_EQUAL_UINT16(0, e.out_max_age_min);
  TEST_ASSERT_TRUE(e.season_on);
  // A partial patch keeps the rest, strings included.
  a = cfg_put(rig, "env", "{\"out_src\":\"mqtt\"}");
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR("https://api.example.org/v1/forecast?current=t",
         rig.settings.env().out_url.view());
  TEST_ASSERT_TRUE(rig.settings.env().out_src == OutdoorSource::Mqtt);
  TEST_ASSERT_EQUAL_UINT(2, rig.changes.count(settings::EnvCodec::kGroup));
}

void test_the_longest_url_and_topic_fit_the_request() {
  Rig rig;
  const std::string url = "https://" + std::string(184, 'h');
  const std::string topic(64, 't');
  const std::string path(32, 'p');
  const Reply a = cfg_put(
      rig, "env",
      "{\"out_src\":\"rest\",\"out_url\":\"" + url + "\",\"out_topic\":\"" +
          topic + "\",\"out_path\":\"" + path + "\"}");
  TEST_ASSERT_EQUAL_UINT16(200, a.status);
  EQ_STR(url, rig.settings.env().out_url.view());
  EQ_STR(topic, rig.settings.env().out_topic.view());
  EQ_STR(path, rig.settings.env().out_path.view());
  // One byte more is a length error, not a decoding failure.
  Rig over;
  const Reply b = cfg_put(
      over, "env",
      "{\"out_url\":\"https://" + std::string(185, 'h') + "\"}");
  TEST_ASSERT_EQUAL_UINT16(400, b.status);
  EQ_STR("length", b.err());
  EQ_STR("out_url", b.field());
  // Far beyond the buffer is refused as well.
  Rig huge;
  const Reply c = cfg_put(
      huge, "env", "{\"out_url\":\"https://" + std::string(400, 'h') + "\"}");
  TEST_ASSERT_EQUAL_UINT16(400, c.status);
  EQ_STR("out_url", c.field());
  TEST_ASSERT_EQUAL_UINT(0, huge.changes.count());
}

void test_outdoor_and_time_zone_errors_name_the_field() {
  const Bad cases[] = {
      {"env", "{\"out_src\":\"cloud\"}", 400, "invalid", "out_src"},
      {"env", "{\"out_src\":1}", 400, "invalid", "out_src"},
      {"env", "{\"out_src\":\"mqtt\"}", 400, "invalid", "out_topic"},
      {"env", "{\"out_src\":\"rest\"}", 400, "invalid", "out_url"},
      {"env", "{\"out_topic\":\"a/+\"}", 400, "format", "out_topic"},
      {"env", "{\"out_url\":\"ftp://h/x\"}", 400, "format", "out_url"},
      {"env", "{\"out_path\":\".a[\"}", 400, "format", "out_path"},
      {"env", "{\"out_poll_min\":0}", 400, "range", "out_poll_min"},
      {"env", "{\"out_poll_min\":1441}", 400, "range", "out_poll_min"},
      {"env", "{\"out_max_age_min\":1441}", 400, "range", "out_max_age_min"},
      {"env", "{\"wall_factor_pct\":49}", 400, "range", "wall_factor_pct"},
      {"env", "{\"wall_factor_pct\":96}", 400, "range", "wall_factor_pct"},
      {"env", "{\"winter_from\":0}", 400, "range", "winter_from"},
      {"env", "{\"winter_to\":13}", 400, "range", "winter_to"},
      {"env", "{\"season_on\":1}", 400, "invalid", "season_on"},
      {"env", "{\"out_url\":null}", 400, "invalid", "out_url"},
      {"net", "{\"tz_offset_min\":841}", 400, "range", "tz_offset_min"},
      {"net", "{\"tz_offset_min\":-721}", 400, "range", "tz_offset_min"},
      {"net", "{\"tz_offset_min\":10}", 400, "format", "tz_offset_min"},
      {"net", "{\"tz_offset_min\":60.5}", 400, "invalid", "tz_offset_min"},
      {"net", "{\"tz_dst\":\"eu \"}", 400, "invalid", "tz_dst"},
      {"net", "{\"tz_dst\":2}", 400, "invalid", "tz_dst"},
  };
  for (const Bad& c : cases) {
    Rig rig;
    const Reply a = cfg_put(rig, c.group, c.body);
    const std::string what = std::string(c.group) + " " + c.body;
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(c.status, a.status, what.c_str());
    EQ_STR(c.code, a.err());
    EQ_STR(c.field, a.field());
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.changes.count(), what.c_str());
  }
}

}  // namespace

void run_config_tests() {
  RUN_TEST(test_unit_and_env_put);
  RUN_TEST(test_env_demand_fields_round_trip);
  RUN_TEST(test_env_outdoor_fields_round_trip);
  RUN_TEST(test_the_longest_url_and_topic_fit_the_request);
  RUN_TEST(test_outdoor_and_time_zone_errors_name_the_field);
  RUN_TEST(test_validation_errors_carry_code_and_field);
}
