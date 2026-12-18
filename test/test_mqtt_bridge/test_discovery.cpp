#include <unity.h>

#include <array>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/product_commands.hpp"
#include "e4m/mqtt_bridge/product_entities.hpp"
#include "e4m/tokens.hpp"
#include "mqtt_fake_transport.hpp"
#include "mqtt_suites.hpp"

using namespace e4m;
using namespace e4m::mqtt_bridge;
using e4m::fakes::MqttFakeTransport;
using e4m::fakes::MqttMsg;

namespace {

using BigDoc = json::BasicDocument<512>;
constexpr json::ParseLimits kBig{512, 6, 4096};

struct Rig {
  EntityFeatures f;
  DiscoveryContext ctx;
  MqttFakeTransport tx;
  DiscoverySequencer seq;
  std::array<char, kMaxDiscoveryPayload + 1> scratch{};

  Rig() {
    f.discovery = true;
    ctx.prefix = "homeassistant";
    ctx.node = "a1b2c3";
    ctx.base = "e4m/hvac-a1b2c3";
    ctx.device = {"e4m_a1b2c3", "hvac-a1b2c3", product::kManufacturer, product::kModel,
                  "1.0.0"};
  }

  // Runs one full pass; returns the number of steps that sent a message.
  size_t pass() {
    ProductCatalog cat(f);
    seq.start();
    size_t sent = 0;
    for (int guard = 0; guard < 100; ++guard) {
      const auto s = seq.step(tx, cat, ctx, scratch.data(), scratch.size());
      if (s == DiscoverySequencer::Step::Sent) ++sent;
      if (s == DiscoverySequencer::Step::Done) break;
    }
    return sent;
  }
};

const MqttMsg* find_config(const Rig& r, std::string_view component,
                           std::string_view object) {
  const std::string topic = "homeassistant/" + std::string(component) + "/" +
                            r.ctx.node.data() + std::string("/") +
                            std::string(object) + "/config";
  return r.tx.last(topic);
}

std::string str(const json::Value& v) {
  char buf[256];
  const auto u = v.unescape(buf, sizeof buf);
  return u.ok ? std::string(buf, u.size) : std::string("<not a string>");
}

std::vector<std::string> str_list(const json::Value& v) {
  std::vector<std::string> out;
  for (const json::Value e : v.elements()) out.push_back(str(e));
  return out;
}

size_t configs_with_payload(const Rig& r) {
  size_t n = 0;
  for (const auto& m : r.tx.published) n += !m.payload.empty();
  return n;
}

// docs/spec/mqtt.md: one discovery message is at most 3 KB. The climate
// document alone needs more than 2 KB with the longest base, host and prefix.
void test_the_documented_limit_is_3kb() {
  TEST_ASSERT_EQUAL(3072, kMaxDiscoveryPayload);
}

void test_full_bsec_build_announces_every_entity() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.f.altitude_set = true;
  TEST_ASSERT_EQUAL(kEntityCount, r.pass());
  TEST_ASSERT_EQUAL(kEntityCount, r.tx.published.size());
  TEST_ASSERT_EQUAL(kEntityCount, configs_with_payload(r));
}

void test_every_message_is_retained_qos1_valid_json_within_the_limit() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.f.altitude_set = true;
  r.pass();
  for (const auto& m : r.tx.published) {
    TEST_ASSERT_TRUE_MESSAGE(m.retain, m.topic.c_str());
    TEST_ASSERT_EQUAL_MESSAGE(1, m.qos, m.topic.c_str());
    TEST_ASSERT_TRUE_MESSAGE(m.payload.size() <= kMaxDiscoveryPayload,
                             m.topic.c_str());
    BigDoc d;
    const auto pr = d.parse(m.payload, kBig);
    TEST_ASSERT_TRUE_MESSAGE(pr.ok(), m.topic.c_str());
    TEST_ASSERT_TRUE_MESSAGE(d.root().is_object(), m.topic.c_str());
  }
}

void test_worst_case_lengths_still_fit_the_limit() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.f.altitude_set = true;
  r.f.heat_supported = true;
  r.f.step = 0.5f;
  const std::string base(kMaxBase, 'b');
  const std::string host(kMaxHostname, 'h');
  const std::string fw(32, 'v');
  const std::string prefix(kMaxDiscoveryPrefix, 'p');
  r.ctx.base = base;
  r.ctx.prefix = prefix;
  r.ctx.device = {"e4m_a1b2c3", host, product::kManufacturer, product::kModel, fw};
  r.pass();
  TEST_ASSERT_EQUAL(kEntityCount, r.tx.published.size());
  size_t biggest = 0;
  for (const auto& m : r.tx.published) {
    biggest = std::max(biggest, m.payload.size());
    TEST_ASSERT_TRUE_MESSAGE(m.payload.size() <= kMaxDiscoveryPayload,
                             m.topic.c_str());
    BigDoc d;
    TEST_ASSERT_TRUE_MESSAGE(d.parse(m.payload, kBig).ok(), m.topic.c_str());
  }
  TEST_ASSERT_TRUE(biggest > 2048);  // the reason for the 3 KB limit
  TEST_ASSERT_TRUE(biggest <= kMaxDiscoveryPayload);
}

// A document that does not fit is counted and never sent half-written.
void test_a_document_over_the_buffer_is_counted_not_published() {
  Rig r;
  ProductCatalog cat(r.f);
  r.seq.start();
  std::array<char, 1200> small{};
  size_t sent = 0;
  for (int guard = 0; guard < 100; ++guard) {
    const auto s = r.seq.step(r.tx, cat, r.ctx, small.data(), small.size());
    if (s == DiscoverySequencer::Step::Sent) ++sent;
    if (s == DiscoverySequencer::Step::Done) break;
  }
  TEST_ASSERT_EQUAL(1, r.seq.build_failures());  // the climate document
  TEST_ASSERT_NULL(find_config(r, "climate", "climate"));
  TEST_ASSERT_EQUAL(sent, r.tx.published.size());
  TEST_ASSERT_TRUE(sent > 0);
}

void test_unique_ids_topics_and_shared_device_block() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.f.altitude_set = true;
  r.pass();
  std::set<std::string> ids;
  std::set<std::string> topics;
  std::string device_text;
  for (const auto& m : r.tx.published) {
    BigDoc d;
    TEST_ASSERT_TRUE(d.parse(m.payload, kBig).ok());
    const json::Value root = d.root();
    const std::string uid = str(root.get("unique_id"));
    TEST_ASSERT_EQUAL_MESSAGE(0, uid.compare(0, 7, "a1b2c3_"), uid.c_str());
    TEST_ASSERT_TRUE_MESSAGE(ids.insert(uid).second, uid.c_str());
    TEST_ASSERT_TRUE(topics.insert(m.topic).second);
    // topic = prefix/component/node/<object>/config, object = id suffix
    const std::string object = uid.substr(7);
    TEST_ASSERT_TRUE_MESSAGE(
        m.topic.find("/a1b2c3/" + object + "/config") != std::string::npos,
        m.topic.c_str());
    TEST_ASSERT_EQUAL_STRING("e4m/hvac-a1b2c3", str(root.get("~")).c_str());

    const json::Value dev = root.get("device");
    TEST_ASSERT_TRUE(dev.is_object());
    TEST_ASSERT_EQUAL_STRING("e4m_a1b2c3",
                             str(dev.get("identifiers").at(0)).c_str());
    TEST_ASSERT_EQUAL_STRING("hvac-a1b2c3", str(dev.get("name")).c_str());
    TEST_ASSERT_EQUAL_STRING("e4m-hvac", str(dev.get("manufacturer")).c_str());
    TEST_ASSERT_EQUAL_STRING("Atom S3 Lite", str(dev.get("model")).c_str());
    TEST_ASSERT_EQUAL_STRING("1.0.0", str(dev.get("sw_version")).c_str());
  }
  TEST_ASSERT_EQUAL(kEntityCount, ids.size());
}

void test_env_entities_follow_the_sensor_kind() {
  struct Case {
    SensorKind kind;
    bool bsec;
    bool altitude;
    std::vector<const char*> present;
    std::vector<const char*> absent;
  };
  const std::vector<Case> cases = {
      {SensorKind::None, false, false, {},
       {"env_temperature", "env_humidity", "env_pressure", "env_dew_point",
        "env_abs_humidity", "env_gas", "env_iaq", "env_pressure_sl"}},
      {SensorKind::Env4, false, false,
       {"env_temperature", "env_humidity", "env_pressure", "env_dew_point",
        "env_abs_humidity"},
       {"env_gas", "env_iaq", "env_static_iaq", "env_gas_pct", "env_co2eq",
        "env_bvoc", "env_pressure_sl"}},
      {SensorKind::Env4, true, true,  // bsec2 flag is meaningless on ENV IV
       {"env_temperature", "env_pressure_sl"},
       {"env_gas", "env_iaq", "env_co2eq"}},
      {SensorKind::Bme688, false, false,
       {"env_temperature", "env_gas"},
       {"env_iaq", "env_static_iaq", "env_gas_pct", "env_co2eq", "env_bvoc",
        "env_pressure_sl"}},
      {SensorKind::Bme688, true, true,
       {"env_temperature", "env_gas", "env_iaq", "env_static_iaq",
        "env_gas_pct", "env_co2eq", "env_bvoc", "env_pressure_sl"},
       {}},
  };
  for (const Case& c : cases) {
    Rig r;
    r.f.sensor_kind = c.kind;
    r.f.bsec2 = c.bsec;
    r.f.altitude_set = c.altitude;
    r.pass();
    for (const char* p : c.present) {
      const MqttMsg* m = find_config(r, "sensor", p);
      TEST_ASSERT_NOT_NULL_MESSAGE(m, p);
      TEST_ASSERT_FALSE_MESSAGE(m->payload.empty(), p);
    }
    for (const char* a : c.absent) {
      const MqttMsg* m = find_config(r, "sensor", a);
      TEST_ASSERT_NOT_NULL_MESSAGE(m, a);  // a removal is sent
      TEST_ASSERT_TRUE_MESSAGE(m->payload.empty(), a);
    }
  }
}

// valid.* exists only on IAQ builds; no entity may depend on it.
void test_discovery_never_references_the_valid_object() {
  struct Build {
    SensorKind kind;
    bool bsec2;
  };
  for (const Build b : {Build{SensorKind::None, false},
                        Build{SensorKind::Env4, false},
                        Build{SensorKind::Bme688, false},
                        Build{SensorKind::Bme688, true}}) {
    Rig r;
    r.f.sensor_kind = b.kind;
    r.f.bsec2 = b.bsec2;
    r.pass();
    for (const auto& m : r.tx.published) {
      TEST_ASSERT_TRUE_MESSAGE(m.payload.find("valid") == std::string::npos,
                               m.topic.c_str());
    }
  }
}

const json::Value avty_entry(const json::Value& root, size_t i) {
  return root.get("avty").at(i);
}

// Which availability the entity classes get (docs/spec/mqtt.md): HVAC
// entities also follow the unit link, env entities the sensor, the rest only
// the device.
void test_availability_lists_follow_the_entity_class() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.f.altitude_set = true;
  r.pass();
  size_t hvac = 0, env = 0, plain = 0;
  for (const auto& m : r.tx.published) {
    BigDoc d;
    TEST_ASSERT_TRUE(d.parse(m.payload, kBig).ok());
    const json::Value root = d.root();
    const std::string uid = str(root.get("unique_id"));
    const std::string object = uid.substr(7);
    const bool is_env = object.compare(0, 4, "env_") == 0;
    const bool is_hvac = object == "climate" || object == "room_temp" ||
                         object == "compressor" || object == "operating";
    TEST_ASSERT_FALSE_MESSAGE(root.get("availability").valid(), uid.c_str());
    TEST_ASSERT_FALSE_MESSAGE(root.get("availability_mode").valid(),
                              uid.c_str());
    if (!is_env && !is_hvac) {
      ++plain;
      TEST_ASSERT_EQUAL_STRING_MESSAGE(
          "~/availability", str(root.get("availability_topic")).c_str(),
          uid.c_str());
      TEST_ASSERT_FALSE_MESSAGE(root.get("avty").valid(), uid.c_str());
      continue;
    }
    TEST_ASSERT_FALSE_MESSAGE(root.get("availability_topic").valid(),
                              uid.c_str());
    TEST_ASSERT_EQUAL_MESSAGE(2, root.get("avty").size(), uid.c_str());
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "all", str(root.get("avty_mode")).c_str(), uid.c_str());
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "~/availability", str(avty_entry(root, 0).get("t")).c_str(),
        uid.c_str());
    TEST_ASSERT_FALSE(avty_entry(root, 0).get("val_tpl").valid());
    const json::Value second = avty_entry(root, 1);
    if (is_env) {
      ++env;
      TEST_ASSERT_EQUAL_STRING_MESSAGE(
          "~/env/availability", str(second.get("t")).c_str(), uid.c_str());
      TEST_ASSERT_FALSE_MESSAGE(second.get("val_tpl").valid(), uid.c_str());
      TEST_ASSERT_EQUAL_STRING("~/env/state",
                               str(root.get("state_topic")).c_str());
    } else {
      ++hvac;
      TEST_ASSERT_EQUAL_STRING_MESSAGE(
          "~/hvac/state", str(second.get("t")).c_str(), uid.c_str());
      TEST_ASSERT_TRUE_MESSAGE(second.get("val_tpl").is_string(),
                               uid.c_str());
    }
  }
  TEST_ASSERT_EQUAL(4, hvac);
  TEST_ASSERT_EQUAL(14, env);
  TEST_ASSERT_EQUAL(5, plain);
  TEST_ASSERT_EQUAL(kEntityCount, hvac + env + plain);
}

// The unit-link entry maps `link` true -> online, false -> offline (or
// missing -> offline), exactly the payloads Home Assistant waits for.
void test_hvac_link_template_maps_link_to_online_offline() {
  Rig r;
  r.pass();
  const std::string_view head = "{{ '";
  const std::string_view mid = "' if value_json.link|default(false) else '";
  const std::string_view tail = "' }}";
  for (const char* o : {"climate", "room_temp", "compressor", "operating"}) {
    const char* comp = std::string_view(o) == "climate"      ? "climate"
                       : std::string_view(o) == "operating" ? "binary_sensor"
                                                            : "sensor";
    const MqttMsg* m = find_config(r, comp, o);
    TEST_ASSERT_NOT_NULL_MESSAGE(m, o);
    BigDoc d;
    TEST_ASSERT_TRUE(d.parse(m->payload, kBig).ok());
    const std::string tpl = str(avty_entry(d.root(), 1).get("val_tpl"));
    TEST_ASSERT_EQUAL_MESSAGE(0, tpl.compare(0, head.size(), head), o);
    const size_t m0 = tpl.find(mid);
    TEST_ASSERT_TRUE_MESSAGE(m0 != std::string::npos, o);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "online", tpl.substr(head.size(), m0 - head.size()).c_str(), o);
    const std::string off = tpl.substr(m0 + mid.size());
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "offline", off.substr(0, off.size() - tail.size()).c_str(), o);
    TEST_ASSERT_EQUAL_MESSAGE(0, off.compare(off.size() - tail.size(),
                                             tail.size(), tail), o);
    // The defaults of `payload_available`/`payload_not_available` apply.
    TEST_ASSERT_FALSE(avty_entry(d.root(), 1).get("pl_avail").valid());
    TEST_ASSERT_FALSE(avty_entry(d.root(), 1).get("pl_not_avail").valid());
  }
}

void test_climate_document() {
  Rig r;
  r.f.min_c = 18;
  r.f.max_c = 30;
  r.f.step = 0.5f;
  r.pass();
  const MqttMsg* m = find_config(r, "climate", "climate");
  TEST_ASSERT_NOT_NULL(m);
  BigDoc d;
  TEST_ASSERT_TRUE(d.parse(m->payload, kBig).ok());
  const json::Value c = d.root();
  TEST_ASSERT_TRUE(c.get("name").is_null());
  const auto modes = str_list(c.get("modes"));
  const std::vector<std::string> want = {"off", "auto", "cool",
                                         "dry", "fan_only", "heat"};
  TEST_ASSERT_TRUE(modes == want);
  TEST_ASSERT_EQUAL(18, *c.get("min_temp").as_int64());
  TEST_ASSERT_EQUAL(30, *c.get("max_temp").as_int64());
  TEST_ASSERT_EQUAL_FLOAT(0.5f, *c.get("temp_step").as_float());
  TEST_ASSERT_EQUAL_FLOAT(0.5f, *c.get("precision").as_float());
  TEST_ASSERT_EQUAL_STRING("C", str(c.get("temp_unit")).c_str());

  const std::vector<std::string> fans = {"auto", "quiet", "1", "2", "3", "4"};
  TEST_ASSERT_TRUE(str_list(c.get("fan_modes")) == fans);
  const std::vector<std::string> vanes = {"auto", "1", "2", "3",
                                          "4",    "5", "swing"};
  TEST_ASSERT_TRUE(str_list(c.get("swing_modes")) == vanes);
  const std::vector<std::string> wide = {"ll", "l",     "c",    "r",
                                         "rr", "split", "swing"};
  TEST_ASSERT_TRUE(str_list(c.get("swing_h_modes")) == wide);

  for (const char* k :
       {"mode_stat_t", "temp_stat_t", "curr_temp_t", "fan_mode_stat_t",
        "swing_mode_stat_t", "swing_h_mode_stat_t", "act_t"}) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE("~/hvac/state", str(c.get(k)).c_str(), k);
  }
  for (const char* k :
       {"mode_cmd_t", "temp_cmd_t", "fan_mode_cmd_t", "swing_mode_cmd_t",
        "swing_h_mode_cmd_t"}) {
    TEST_ASSERT_EQUAL_STRING_MESSAGE("~/hvac/set", str(c.get(k)).c_str(), k);
  }
  for (const char* k :
       {"mode_stat_tpl", "mode_cmd_tpl", "temp_stat_tpl", "temp_cmd_tpl",
        "curr_temp_tpl", "fan_mode_stat_tpl", "fan_mode_cmd_tpl",
        "swing_mode_stat_tpl", "swing_mode_cmd_tpl", "swing_h_mode_stat_tpl",
        "swing_h_mode_cmd_tpl", "act_tpl"}) {
    TEST_ASSERT_FALSE_MESSAGE(str(c.get(k)).empty(), k);
    TEST_ASSERT_TRUE_MESSAGE(c.get(k).is_string(), k);
  }
  TEST_ASSERT_EQUAL_STRING("{{ value_json.room_temp|default('None') }}",
                           str(c.get("curr_temp_tpl")).c_str());
}

void test_climate_without_heat_and_with_whole_degree_step() {
  Rig r;
  r.f.heat_supported = false;
  r.f.step = 1.0f;
  r.pass();
  BigDoc d;
  TEST_ASSERT_TRUE(
      d.parse(find_config(r, "climate", "climate")->payload, kBig).ok());
  const auto modes = str_list(d.root().get("modes"));
  const std::vector<std::string> want = {"off", "auto", "cool", "dry",
                                         "fan_only"};
  TEST_ASSERT_TRUE(modes == want);
  TEST_ASSERT_EQUAL_FLOAT(1.0f, *d.root().get("temp_step").as_float());
}

void test_climate_template_braces_balance() {
  Rig r;
  r.pass();
  BigDoc d;
  TEST_ASSERT_TRUE(
      d.parse(find_config(r, "climate", "climate")->payload, kBig).ok());
  for (const json::Member mem : d.root().members()) {
    if (!mem.value.is_string()) continue;
    const std::string v = str(mem.value);
    auto count = [&v](const char* pat) {
      size_t n = 0;
      for (size_t p = v.find(pat); p != std::string::npos;
           p = v.find(pat, p + 2))
        ++n;
      return n;
    };
    TEST_ASSERT_EQUAL_MESSAGE(count("{{"), count("}}"), v.c_str());
    TEST_ASSERT_EQUAL_MESSAGE(count("{%"), count("%}"), v.c_str());
    TEST_ASSERT_EQUAL_MESSAGE(count("{% if"), count("{% endif"), v.c_str());
  }
}

// Replace the single `{{ value }}` style placeholders and render the JSON.
std::string render_simple(std::string tpl, const std::string& value) {
  const std::string pat = "{{ value }}";
  for (size_t p = tpl.find(pat); p != std::string::npos; p = tpl.find(pat))
    tpl.replace(p, pat.size(), value);
  return tpl;
}

void test_command_templates_emit_input_that_hvac_set_accepts() {
  Rig r;
  r.pass();
  BigDoc d;
  TEST_ASSERT_TRUE(
      d.parse(find_config(r, "climate", "climate")->payload, kBig).ok());
  const json::Value c = d.root();

  const auto t = parse_hvac_set(
      render_simple(str(c.get("temp_cmd_tpl")), "22.5"));
  TEST_ASSERT_EQUAL(CmdParseError::None, t.error);
  TEST_ASSERT_EQUAL_FLOAT(22.5f, *t.patch.setpoint_c);

  for (const char* tok : {"auto", "quiet", "1", "2", "3", "4"}) {
    const auto p = parse_hvac_set(
        render_simple(str(c.get("fan_mode_cmd_tpl")), tok));
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::None, p.error, tok);
    TEST_ASSERT_EQUAL(*parse_fan(tok), *p.patch.fan);
  }
  for (const char* tok : {"auto", "1", "2", "3", "4", "5", "swing"}) {
    const auto p = parse_hvac_set(
        render_simple(str(c.get("swing_mode_cmd_tpl")), tok));
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::None, p.error, tok);
    TEST_ASSERT_EQUAL(*parse_vane(tok), *p.patch.vane);
  }
  for (const char* tok : {"ll", "l", "c", "r", "rr", "split", "swing"}) {
    const auto p = parse_hvac_set(render_simple(
        str(c.get("swing_h_mode_cmd_tpl")), tok));
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::None, p.error, tok);
    TEST_ASSERT_EQUAL(*parse_wide_vane(tok), *p.patch.wide_vane);
  }

  // mode: {% if value=='off' %}A{% else %}B{% endif %}
  const std::string mt = str(c.get("mode_cmd_tpl"));
  const size_t a0 = mt.find("%}", mt.find("{% if")) + 2;
  const size_t a1 = mt.find("{% else %}");
  const size_t b0 = a1 + std::string("{% else %}").size();
  const size_t b1 = mt.find("{% endif %}");
  TEST_ASSERT_TRUE(a0 < a1 && b0 < b1);
  const std::string off_branch = mt.substr(a0, a1 - a0);
  const auto off = parse_hvac_set(off_branch);
  TEST_ASSERT_EQUAL(CmdParseError::None, off.error);
  TEST_ASSERT_EQUAL(Power::Off, *off.patch.power);
  TEST_ASSERT_FALSE(off.patch.mode.has_value());

  const std::string on_branch = mt.substr(b0, b1 - b0);
  const std::string expr = "{{ 'fan' if value=='fan_only' else value }}";
  TEST_ASSERT_TRUE(on_branch.find(expr) != std::string::npos);
  struct Map {
    const char* ha;
    Mode mode;
  };
  for (const Map m : {Map{"auto", Mode::Auto}, Map{"cool", Mode::Cool},
                      Map{"dry", Mode::Dry}, Map{"fan_only", Mode::Fan},
                      Map{"heat", Mode::Heat}}) {
    std::string txt = on_branch;
    const std::string rendered = (std::string(m.ha) == "fan_only")
                                     ? "fan"
                                     : std::string(m.ha);
    txt.replace(txt.find(expr), expr.size(), rendered);
    const auto p = parse_hvac_set(txt);
    TEST_ASSERT_EQUAL_MESSAGE(CmdParseError::None, p.error, m.ha);
    TEST_ASSERT_EQUAL(Power::On, *p.patch.power);
    TEST_ASSERT_EQUAL(m.mode, *p.patch.mode);
  }
}

void test_sensor_device_classes_units_and_state_class() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.f.altitude_set = true;
  r.pass();
  struct Want {
    const char* comp;
    const char* object;
    const char* dc;    // nullptr = key must be absent
    const char* unit;  // nullptr = key must be absent
    const char* field;
  };
  const Want want[] = {
      {"sensor", "room_temp", "temperature", "\xC2\xB0" "C", "room_temp"},
      {"sensor", "compressor", "frequency", "Hz", "compressor_hz"},
      {"binary_sensor", "operating", "running", nullptr, "operating"},
      {"sensor", "env_temperature", "temperature", "\xC2\xB0" "C",
       "temperature"},
      {"sensor", "env_humidity", "humidity", "%", "humidity"},
      {"sensor", "env_pressure", "pressure", "hPa", "pressure"},
      {"sensor", "env_pressure_sl", "pressure", "hPa", "pressure_sl"},
      {"sensor", "env_dew_point", "temperature", "\xC2\xB0" "C", "dew_point"},
      {"sensor", "env_abs_humidity", nullptr, "g/m\xC2\xB3", "abs_humidity"},
      {"sensor", "env_gas", nullptr, "k\xCE\xA9", "gas_kohm"},
      {"sensor", "env_iaq", "aqi", nullptr, "iaq"},
      {"sensor", "env_static_iaq", "aqi", nullptr, "static_iaq"},
      {"sensor", "env_gas_pct", nullptr, "%", "gas_pct"},
      {"sensor", "env_co2eq", nullptr, "ppm", "co2eq"},
      {"sensor", "env_bvoc", nullptr, "ppm", "bvoc"},
      {"sensor", "wifi_rssi", "signal_strength", "dBm", "rssi"},
      {"sensor", "uptime", "duration", "s", "uptime_s"},
      {"sensor", "ip", nullptr, nullptr, "ip"},
      {"sensor", "firmware", nullptr, nullptr, "fw"},
  };
  for (const Want& w : want) {
    const MqttMsg* m = find_config(r, w.comp, w.object);
    TEST_ASSERT_NOT_NULL_MESSAGE(m, w.object);
    BigDoc d;
    TEST_ASSERT_TRUE(d.parse(m->payload, kBig).ok());
    const json::Value root = d.root();
    TEST_ASSERT_EQUAL_MESSAGE(w.dc != nullptr, root.get("device_class").valid(),
                              w.object);
    if (w.dc) {
      TEST_ASSERT_EQUAL_STRING_MESSAGE(w.dc, str(root.get("device_class")).c_str(),
                                       w.object);
    }
    TEST_ASSERT_EQUAL_MESSAGE(w.unit != nullptr,
                              root.get("unit_of_measurement").valid(), w.object);
    if (w.unit) {
      TEST_ASSERT_EQUAL_STRING_MESSAGE(
          w.unit, str(root.get("unit_of_measurement")).c_str(), w.object);
    }
    const std::string tpl = str(root.get("value_template"));
    TEST_ASSERT_TRUE_MESSAGE(tpl.find(w.field) != std::string::npos, w.object);
    const bool env = std::string_view(w.object).substr(0, 4) == "env_";
    if (env || std::string_view(w.object) == "room_temp") {
      TEST_ASSERT_EQUAL_STRING_MESSAGE(
          "measurement", str(root.get("state_class")).c_str(), w.object);
    }
  }
}

void test_estimates_have_no_device_class() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.pass();
  for (const char* o : {"env_co2eq", "env_bvoc", "env_gas_pct"}) {
    BigDoc d;
    TEST_ASSERT_TRUE(d.parse(find_config(r, "sensor", o)->payload, kBig).ok());
    TEST_ASSERT_FALSE_MESSAGE(d.root().get("device_class").valid(), o);
  }
}

void test_sys_entities_are_diagnostic_and_hidden_except_rssi() {
  Rig r;
  r.pass();
  for (const char* o : {"wifi_rssi", "uptime", "ip", "firmware"}) {
    BigDoc d;
    TEST_ASSERT_TRUE(d.parse(find_config(r, "sensor", o)->payload, kBig).ok());
    const json::Value root = d.root();
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "diagnostic", str(root.get("entity_category")).c_str(), o);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("~/sys/state",
                                     str(root.get("state_topic")).c_str(), o);
    const bool rssi = std::string_view(o) == "wifi_rssi";
    if (rssi) {
      TEST_ASSERT_FALSE(root.get("enabled_by_default").valid());
    } else {
      TEST_ASSERT_EQUAL(false, *root.get("enabled_by_default").as_bool());
    }
  }
  BigDoc d;
  TEST_ASSERT_TRUE(
      d.parse(find_config(r, "sensor", "compressor")->payload, kBig).ok());
  TEST_ASSERT_EQUAL_STRING("diagnostic",
                           str(d.root().get("entity_category")).c_str());
}

void test_demand_binary_sensors() {
  struct Case {
    const char* object;
    const char* name;
    const char* field;
  };
  const Case cases[] = {{"env_ventilate", "Ventilate", "ventilate"},
                        {"env_humidify", "Humidify", "humidify"}};
  Rig r;
  r.f.sensor_kind = SensorKind::Env4;  // no IAQ needed
  r.pass();
  for (const Case& c : cases) {
    const MqttMsg* m = find_config(r, "binary_sensor", c.object);
    TEST_ASSERT_NOT_NULL_MESSAGE(m, c.object);
    BigDoc d;
    TEST_ASSERT_TRUE(d.parse(m->payload, kBig).ok());
    const json::Value root = d.root();
    TEST_ASSERT_EQUAL_STRING(c.name, str(root.get("name")).c_str());
    TEST_ASSERT_EQUAL_STRING(("a1b2c3_" + std::string(c.object)).c_str(),
                             str(root.get("unique_id")).c_str());
    TEST_ASSERT_EQUAL_STRING("~/env/state",
                             str(root.get("state_topic")).c_str());
    // A missing field (unknown) must not read as OFF.
    const std::string field = std::string("value_json.") + c.field;
    const std::string want = "{{ 'None' if " + field +
                             " is not defined else 'ON' if " + field +
                             " else 'OFF' }}";
    TEST_ASSERT_EQUAL_STRING(want.c_str(),
                             str(root.get("value_template")).c_str());
    for (const char* none : {"device_class", "unit_of_measurement",
                             "state_class", "entity_category",
                             "enabled_by_default"}) {
      TEST_ASSERT_FALSE_MESSAGE(root.get(none).valid(), none);
    }
    TEST_ASSERT_EQUAL_STRING(
        "~/availability", str(avty_entry(root, 0).get("t")).c_str());
    TEST_ASSERT_EQUAL_STRING(
        "~/env/availability", str(avty_entry(root, 1).get("t")).c_str());
    TEST_ASSERT_EQUAL_STRING("all", str(root.get("avty_mode")).c_str());
  }
}

void test_demand_binary_sensors_follow_sensor_presence_and_discovery() {
  struct Case {
    bool discovery;
    SensorKind kind;
    bool announced;
  };
  for (const Case c : {Case{true, SensorKind::None, false},
                       Case{true, SensorKind::Bme688, true},
                       Case{false, SensorKind::Bme688, false}}) {
    Rig r;
    r.f.discovery = c.discovery;
    r.f.sensor_kind = c.kind;
    r.pass();
    for (const char* o : {"env_ventilate", "env_humidify"}) {
      const MqttMsg* m = find_config(r, "binary_sensor", o);
      TEST_ASSERT_NOT_NULL_MESSAGE(m, o);  // config or removal
      TEST_ASSERT_TRUE(m->retain);
      TEST_ASSERT_EQUAL_MESSAGE(c.announced, !m->payload.empty(), o);
    }
  }
}

// The count documented in docs/spec/mqtt.md.
void test_the_catalog_has_23_messages() {
  TEST_ASSERT_EQUAL(23, kEntityCount);
}

void test_operating_and_reboot_entities() {
  Rig r;
  r.pass();
  BigDoc d;
  TEST_ASSERT_TRUE(
      d.parse(find_config(r, "binary_sensor", "operating")->payload, kBig).ok());
  TEST_ASSERT_EQUAL_STRING("~/hvac/state",
                           str(d.root().get("state_topic")).c_str());
  TEST_ASSERT_EQUAL_STRING("running",
                           str(d.root().get("device_class")).c_str());

  BigDoc b;
  const MqttMsg* m = find_config(r, "button", "reboot");
  TEST_ASSERT_NOT_NULL(m);
  TEST_ASSERT_TRUE(b.parse(m->payload, kBig).ok());
  TEST_ASSERT_EQUAL_STRING("~/sys/set",
                           str(b.root().get("command_topic")).c_str());
  TEST_ASSERT_EQUAL_STRING("config", str(b.root().get("entity_category")).c_str());
  const auto cmd = parse_sys_set(str(b.root().get("payload_press")));
  TEST_ASSERT_EQUAL(CmdParseError::None, cmd.error);
  TEST_ASSERT_TRUE(cmd.reboot);
}

void test_discovery_off_sends_empty_retained_removals_once() {
  Rig r;
  r.f.discovery = false;
  TEST_ASSERT_EQUAL(kEntityCount, r.pass());
  for (const auto& m : r.tx.published) {
    TEST_ASSERT_TRUE_MESSAGE(m.payload.empty(), m.topic.c_str());
    TEST_ASSERT_TRUE_MESSAGE(m.retain, m.topic.c_str());
    TEST_ASSERT_EQUAL(1, m.qos);
    TEST_ASSERT_EQUAL(0, m.topic.compare(0, 14, "homeassistant/"));
  }
  r.tx.clear();
  TEST_ASSERT_EQUAL(0, r.pass());  // already removed since boot
  TEST_ASSERT_TRUE(r.tx.published.empty());
}

void test_turning_discovery_off_removes_what_was_announced() {
  Rig r;
  r.f.sensor_kind = SensorKind::Env4;
  r.pass();
  const size_t announced = configs_with_payload(r);
  TEST_ASSERT_TRUE(announced > 0);
  r.tx.clear();
  r.f.discovery = false;
  // Only entities that were announced need a removal; others were removed
  // at the first pass already.
  TEST_ASSERT_EQUAL(announced, r.pass());
  for (const auto& m : r.tx.published) TEST_ASSERT_TRUE(m.payload.empty());
  r.tx.clear();
  r.f.discovery = true;
  TEST_ASSERT_EQUAL(announced, r.pass());
  for (const auto& m : r.tx.published) TEST_ASSERT_FALSE(m.payload.empty());
}

void test_entities_that_disappear_are_removed() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.pass();
  TEST_ASSERT_FALSE(find_config(r, "sensor", "env_iaq")->payload.empty());
  r.tx.clear();
  r.f.bsec2 = false;
  r.f.heat_supported = false;
  r.pass();
  const MqttMsg* iaq = find_config(r, "sensor", "env_iaq");
  TEST_ASSERT_NOT_NULL(iaq);
  TEST_ASSERT_TRUE(iaq->payload.empty());
  // Entities still enabled are announced again (payload may have changed).
  TEST_ASSERT_FALSE(find_config(r, "climate", "climate")->payload.empty());
  // Already-removed entities (e.g. pressure_sl) are not sent twice.
  TEST_ASSERT_EQUAL(nullptr, find_config(r, "sensor", "env_pressure_sl"));
}

void test_one_message_per_step_and_done_sends_nothing() {
  Rig r;
  ProductCatalog cat(r.f);
  r.seq.start();
  size_t before = 0;
  size_t steps = 0;
  for (;;) {
    const auto s = r.seq.step(r.tx, cat, r.ctx, r.scratch.data(),
                              r.scratch.size());
    if (s == DiscoverySequencer::Step::Done) break;
    TEST_ASSERT_EQUAL(DiscoverySequencer::Step::Sent, s);
    TEST_ASSERT_EQUAL(before + 1, r.tx.published.size());
    before = r.tx.published.size();
    TEST_ASSERT_TRUE(++steps < 100);
  }
  TEST_ASSERT_EQUAL(before, r.tx.published.size());
  TEST_ASSERT_FALSE(r.seq.active());
  TEST_ASSERT_EQUAL(DiscoverySequencer::Step::Idle,
                    r.seq.step(r.tx, cat, r.ctx, r.scratch.data(),
                               r.scratch.size()));
}

void test_failed_publish_keeps_the_cursor_and_retries_the_same_entity() {
  Rig r;
  ProductCatalog cat(r.f);
  r.seq.start();
  TEST_ASSERT_EQUAL(DiscoverySequencer::Step::Sent,
                    r.seq.step(r.tx, cat, r.ctx, r.scratch.data(),
                               r.scratch.size()));
  const std::string first = r.tx.published[0].topic;
  r.tx.fail_next = 2;
  TEST_ASSERT_EQUAL(DiscoverySequencer::Step::Failed,
                    r.seq.step(r.tx, cat, r.ctx, r.scratch.data(),
                               r.scratch.size()));
  TEST_ASSERT_EQUAL(DiscoverySequencer::Step::Failed,
                    r.seq.step(r.tx, cat, r.ctx, r.scratch.data(),
                               r.scratch.size()));
  TEST_ASSERT_EQUAL(1, r.tx.published.size());
  TEST_ASSERT_EQUAL(DiscoverySequencer::Step::Sent,
                    r.seq.step(r.tx, cat, r.ctx, r.scratch.data(),
                               r.scratch.size()));
  TEST_ASSERT_EQUAL(2, r.tx.published.size());
  TEST_ASSERT_TRUE(r.tx.published[1].topic != first);
  std::set<std::string> topics;
  size_t guard = 0;
  while (r.seq.step(r.tx, cat, r.ctx, r.scratch.data(), r.scratch.size()) !=
             DiscoverySequencer::Step::Done &&
         ++guard < 100) {
  }
  for (const auto& m : r.tx.published)
    TEST_ASSERT_TRUE_MESSAGE(topics.insert(m.topic).second, m.topic.c_str());
}

void test_no_secret_shaped_key_in_any_document() {
  Rig r;
  r.f.sensor_kind = SensorKind::Bme688;
  r.f.bsec2 = true;
  r.pass();
  for (const auto& m : r.tx.published) {
    for (const char* bad : {"password", "passwd", "psk", "secret", "token",
                            "username", "\"user\""}) {
      TEST_ASSERT_TRUE_MESSAGE(m.payload.find(bad) == std::string::npos, bad);
    }
  }
}

}  // namespace

void run_discovery_tests() {
  RUN_TEST(test_the_documented_limit_is_3kb);
  RUN_TEST(test_full_bsec_build_announces_every_entity);
  RUN_TEST(test_every_message_is_retained_qos1_valid_json_within_the_limit);
  RUN_TEST(test_worst_case_lengths_still_fit_the_limit);
  RUN_TEST(test_a_document_over_the_buffer_is_counted_not_published);
  RUN_TEST(test_unique_ids_topics_and_shared_device_block);
  RUN_TEST(test_env_entities_follow_the_sensor_kind);
  RUN_TEST(test_discovery_never_references_the_valid_object);
  RUN_TEST(test_availability_lists_follow_the_entity_class);
  RUN_TEST(test_hvac_link_template_maps_link_to_online_offline);
  RUN_TEST(test_climate_document);
  RUN_TEST(test_climate_without_heat_and_with_whole_degree_step);
  RUN_TEST(test_climate_template_braces_balance);
  RUN_TEST(test_command_templates_emit_input_that_hvac_set_accepts);
  RUN_TEST(test_sensor_device_classes_units_and_state_class);
  RUN_TEST(test_estimates_have_no_device_class);
  RUN_TEST(test_sys_entities_are_diagnostic_and_hidden_except_rssi);
  RUN_TEST(test_demand_binary_sensors);
  RUN_TEST(test_demand_binary_sensors_follow_sensor_presence_and_discovery);
  RUN_TEST(test_the_catalog_has_23_messages);
  RUN_TEST(test_operating_and_reboot_entities);
  RUN_TEST(test_discovery_off_sends_empty_retained_removals_once);
  RUN_TEST(test_turning_discovery_off_removes_what_was_announced);
  RUN_TEST(test_entities_that_disappear_are_removed);
  RUN_TEST(test_one_message_per_step_and_done_sends_nothing);
  RUN_TEST(test_failed_publish_keeps_the_cursor_and_retries_the_same_entity);
  RUN_TEST(test_no_secret_shaped_key_in_any_document);
}
