#include "e4m/mqtt_bridge/product_commands.hpp"

#include <cmath>
#include <limits>

#include "e4m/json/json.hpp"
#include "e4m/tokens.hpp"

namespace e4m::mqtt_bridge {
namespace {

using Doc = json::BasicDocument<32>;
// A valid command has <= 13 tokens; the rest of the pool is slack for
// ignored unknown keys.
constexpr json::ParseLimits kLimits{32, 4, kMaxCommandBytes};
constexpr size_t kTokenBuf = 16;

enum class Field : uint8_t { Absent, Ok, Bad };

// Wrong JSON type, undecodable text and unknown tokens are all Bad.
template <typename T, typename ParseFn>
Field token_field(const json::Value& obj, std::string_view key, ParseFn fn,
                  std::optional<T>& out) {
  const json::Value v = obj.get(key);
  if (!v.valid()) return Field::Absent;
  if (!v.is_string()) return Field::Bad;
  char buf[kTokenBuf];
  const json::Unescaped u = v.unescape(buf, sizeof buf);
  if (!u.ok || u.truncated) return Field::Bad;
  out = fn(std::string_view(buf, u.size));
  return out ? Field::Ok : Field::Bad;
}

std::optional<float> finite_float(const json::Value& v) {
  if (!v.is_number()) return std::nullopt;
  const std::optional<double> d = v.as_double();
  if (!d || !std::isfinite(*d)) return std::nullopt;
  constexpr double kMax = std::numeric_limits<float>::max();
  if (*d > kMax || *d < -kMax) return std::nullopt;
  return static_cast<float>(*d);
}

CmdParseError from_parse(const json::ParseResult& r) {
  return r.ok() ? CmdParseError::None : CmdParseError::Json;
}

}  // namespace

HvacSetParse parse_hvac_set(std::string_view payload) {
  HvacSetParse out;
  Doc doc;
  if (const CmdParseError e = from_parse(doc.parse(payload, kLimits));
      e != CmdParseError::None) {
    out.error = e;
    return out;
  }
  const json::Value root = doc.root();
  if (!root.is_object()) {
    out.error = CmdParseError::Invalid;
    return out;
  }

  SettingsPatch p;
  bool bad = false;
  auto take = [&bad](Field f) { bad = bad || f == Field::Bad; };
  take(token_field<Power>(root, "power", parse_power, p.power));
  take(token_field<Mode>(root, "mode", parse_mode, p.mode));
  take(token_field<Fan>(root, "fan", parse_fan, p.fan));
  take(token_field<Vane>(root, "vane", parse_vane, p.vane));
  take(token_field<WideVane>(root, "wide_vane", parse_wide_vane,
                             p.wide_vane));
  const json::Value sp = root.get("setpoint");
  if (sp.valid()) {
    p.setpoint_c = finite_float(sp);
    bad = bad || !p.setpoint_c;
  }

  if (bad || p.empty()) {
    out.error = CmdParseError::Invalid;
    return out;
  }
  out.patch = p;
  return out;
}

RemoteTempParse parse_remote_temp(std::string_view payload) {
  RemoteTempParse out;
  Doc doc;
  const json::ParseResult pr = doc.parse(payload, kLimits);
  if (pr.error == json::Error::Empty) {
    out.clear = true;
    return out;
  }
  if (!pr.ok()) {
    out.error = CmdParseError::Json;
    return out;
  }
  json::Value v = doc.root();
  if (v.is_object()) v = v.get("temp");
  if (v.is_null()) {
    out.clear = true;
    return out;
  }
  const std::optional<float> f = finite_float(v);
  if (!f) {
    out.error = CmdParseError::Invalid;
  } else if (*f < kRemoteTempMinC || *f > kRemoteTempMaxC) {
    out.error = CmdParseError::Range;
  } else {
    out.value_c = *f;
  }
  return out;
}

SysSetParse parse_sys_set(std::string_view payload) {
  SysSetParse out;
  Doc doc;
  if (const CmdParseError e = from_parse(doc.parse(payload, kLimits));
      e != CmdParseError::None) {
    out.error = e;
    return out;
  }
  const json::Value root = doc.root();
  if (!root.is_object()) {
    out.error = CmdParseError::Invalid;
    return out;
  }

  bool reboot = false;
  std::optional<bool> mqtt_log;
  std::optional<bool> packets;
  bool bad = false;
  bool any = false;

  const json::Value rb = root.get("reboot");
  if (rb.valid()) {
    any = true;
    if (const std::optional<bool> b = rb.as_bool()) {
      reboot = *b;
    } else {
      bad = true;
    }
  }
  const json::Value dbg = root.get("debug");
  if (dbg.valid()) {
    any = true;
    if (!dbg.is_object()) {
      bad = true;
    } else {
      auto flag = [&bad](const json::Value& v, std::optional<bool>& dst) {
        if (!v.valid()) return;
        dst = v.as_bool();
        bad = bad || !dst;
      };
      flag(dbg.get("mqtt_log"), mqtt_log);
      flag(dbg.get("packets"), packets);
    }
  }

  if (bad || !any) {
    out.error = CmdParseError::Invalid;
    return out;
  }
  out.reboot = reboot;
  out.mqtt_log = mqtt_log;
  out.packets = packets;
  return out;
}

}  // namespace e4m::mqtt_bridge
