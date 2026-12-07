#include "e4m/settings/group_net.hpp"

#include "e4m/settings/codec_io.hpp"

namespace e4m::settings {
namespace {

NetPatch to_patch(const NetSettings& v) {
  NetPatch p;
  p.hostname = v.hostname.view();
  p.ssid = v.ssid.view();
  p.psk = v.psk.view();
  p.ntp_server = v.ntp_server.view();
  return p;
}

}  // namespace

NetPublic public_view(const NetSettings& v) {
  NetPublic p;
  p.hostname = v.hostname;
  p.ssid = v.ssid;
  p.psk_set = !v.psk.empty();
  p.ntp_server = v.ntp_server;
  return p;
}

NetSettings NetCodec::defaults(const DeviceContext& ctx) {
  NetSettings s;
  s.hostname = default_hostname(ctx.mac);
  s.ntp_server.set("pool.ntp.org");
  return s;
}

void NetCodec::validate(const Value&, const Patch& p, Errors& errs) {
  if (p.hostname) {
    if (const Check c = check_hostname(*p.hostname)) errs.add("hostname", *c);
  }
  if (p.ssid) {
    if (const Check c = check_text(*p.ssid, kSsidMax)) errs.add("ssid", *c);
  }
  if (p.psk) {
    if (const Check c = check_psk(*p.psk)) {
      errs.add("psk", *c);
    } else if (p.clear_psk && !p.psk->empty()) {
      errs.add("psk", ErrorCode::Cross);
    }
  }
  if (p.ntp_server) {
    if (const Check c = check_host(*p.ntp_server, kHostMax)) {
      errs.add("ntp_server", *c);
    }
  }
}

NetSettings NetCodec::apply(const Value& current, const Patch& p) {
  Value v = current;
  if (p.hostname) v.hostname.set(*p.hostname);
  if (p.ssid) v.ssid.set(*p.ssid);
  if (p.psk) v.psk.set(*p.psk);
  if (p.clear_psk) v.psk.clear();
  if (p.ntp_server) v.ntp_server.set(*p.ntp_server);
  return v;
}

size_t NetCodec::serialize(const Value& v, uint8_t* out, size_t cap) {
  Writer w(out, cap);
  w.str(v.hostname);
  w.str(v.ssid);
  w.str(v.psk);
  w.str(v.ntp_server);
  return w.size();
}

bool NetCodec::deserialize(uint8_t, const uint8_t* p, size_t n, Value& out) {
  Reader r(p, n);
  Value v;
  if (!(r.str(v.hostname) && r.str(v.ssid) && r.str(v.psk) &&
        r.str(v.ntp_server)) ||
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
