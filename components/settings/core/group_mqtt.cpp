#include "e4m/settings/group_mqtt.hpp"

#include "e4m/settings/codec_io.hpp"

namespace e4m::settings {
namespace {

bool in(int32_t v, int32_t lo, int32_t hi) { return v >= lo && v <= hi; }

MqttPatch to_patch(const MqttSettings& v) {
  MqttPatch p;
  p.host = v.host.view();
  p.port = v.port;
  p.user = v.user.view();
  p.password = v.password.view();
  p.base_topic = v.base_topic.view();
  p.discovery = v.discovery;
  p.discovery_prefix = v.discovery_prefix.view();
  p.env_interval_s = v.env_interval_s;
  return p;
}

}  // namespace

MqttPublic public_view(const MqttSettings& v) {
  MqttPublic p;
  p.host = v.host;
  p.port = v.port;
  p.user = v.user;
  p.password_set = !v.password.empty();
  p.base_topic = v.base_topic;
  p.discovery = v.discovery;
  p.discovery_prefix = v.discovery_prefix;
  p.env_interval_s = v.env_interval_s;
  return p;
}

MqttSettings MqttCodec::defaults(const DeviceContext&) {
  MqttSettings s;
  s.base_topic.set("e4m/{host}");
  s.discovery_prefix.set("homeassistant");
  return s;
}

void MqttCodec::validate(const Value&, const Patch& p, Errors& errs) {
  if (p.host) {
    if (const Check c = check_host(*p.host, kHostMax)) errs.add("host", *c);
  }
  if (p.port && !in(*p.port, 1, 65535)) errs.add("port", ErrorCode::Range);
  if (p.user) {
    if (const Check c = check_text(*p.user, kCredentialMax)) {
      errs.add("user", *c);
    }
  }
  if (p.password) {
    if (const Check c = check_text(*p.password, kCredentialMax)) {
      errs.add("password", *c);
    } else if (p.clear_password && !p.password->empty()) {
      errs.add("password", ErrorCode::Cross);
    }
  }
  if (p.base_topic) {
    if (const Check c = check_base_topic(*p.base_topic)) {
      errs.add("base_topic", *c);
    }
  }
  if (p.discovery_prefix) {
    if (const Check c = check_topic_safe(*p.discovery_prefix, kPrefixMax)) {
      errs.add("discovery_prefix", *c);
    }
  }
  if (p.env_interval_s && !in(*p.env_interval_s, 10, 300)) {
    errs.add("env_interval_s", ErrorCode::Range);
  }
}

MqttSettings MqttCodec::apply(const Value& current, const Patch& p) {
  Value v = current;
  if (p.host) v.host.set(*p.host);
  if (p.port) v.port = static_cast<uint16_t>(*p.port);
  if (p.user) v.user.set(*p.user);
  if (p.password) v.password.set(*p.password);
  if (p.clear_password) v.password.clear();
  if (p.base_topic) v.base_topic.set(*p.base_topic);
  if (p.discovery) v.discovery = *p.discovery;
  if (p.discovery_prefix) v.discovery_prefix.set(*p.discovery_prefix);
  if (p.env_interval_s) {
    v.env_interval_s = static_cast<uint16_t>(*p.env_interval_s);
  }
  return v;
}

size_t MqttCodec::serialize(const Value& v, uint8_t* out, size_t cap) {
  Writer w(out, cap);
  w.str(v.host);
  w.u16(v.port);
  w.str(v.user);
  w.str(v.password);
  w.str(v.base_topic);
  w.boolean(v.discovery);
  w.str(v.discovery_prefix);
  w.u16(v.env_interval_s);
  return w.size();
}

bool MqttCodec::deserialize(uint8_t, const uint8_t* p, size_t n, Value& out) {
  Reader r(p, n);
  Value v;
  if (!(r.str(v.host) && r.u16(v.port) && r.str(v.user) && r.str(v.password) &&
        r.str(v.base_topic) && r.boolean(v.discovery) &&
        r.str(v.discovery_prefix) && r.u16(v.env_interval_s)) ||
      !r.finished()) {
    return false;
  }
  Errors errs;
  validate(v, to_patch(v), errs);
  if (!errs.empty()) return false;
  out = v;
  return true;
}

}  // namespace e4m::settings
