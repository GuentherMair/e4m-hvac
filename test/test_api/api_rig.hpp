#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unity.h>
#include <vector>

#include "api_fake_ports.hpp"
#include "api_fast_crypto.hpp"
#include "auth_fake_crypto.hpp"
#include "e4m/product_api/routes.hpp"
#include "e4m/api/api.hpp"
#include "e4m/auth/lockout.hpp"
#include "e4m/auth/password.hpp"
#include "e4m/auth/session.hpp"
#include "e4m/json/json.hpp"
#include "fake_clock.hpp"
#include "ota_fake_writer.hpp"
#include "settings_fake_sink.hpp"
#include "settings_fake_store.hpp"

namespace apitest {

using namespace e4m;

constexpr const char* kAdminPassword = "correct horse";
constexpr const char* kProject = "e4m-hvac";
constexpr uint64_t kSec = 1'000'000;

// Hash the admin password once per binary.
inline const std::array<uint8_t, auth::kRecordSize>& admin_record() {
  static const std::array<uint8_t, auth::kRecordSize> rec = [] {
    fakes::ApiFastCrypto crypto;
    auth::fakes::FakeRandom random(7);
    const auto r = auth::make_record(kAdminPassword, crypto, random);
    return auth::serialize(*r);
  }();
  return rec;
}

// A valid ESP32-S3 app image (header, first segment header, app
// descriptor with the project name, then filler), `size` >= 256 bytes.
inline std::vector<uint8_t> make_image(size_t size = 4096,
                                       std::string_view project = kProject) {
  std::vector<uint8_t> v(size, 0);
  auto le32 = [&](size_t at, uint32_t x) {
    for (size_t i = 0; i < 4; ++i) v[at + i] = uint8_t(x >> (8 * i));
  };
  v[0] = 0xE9;
  v[1] = 5;
  v[12] = uint8_t(ota::kChipIdEsp32S3);
  le32(24, 0x3C010020);
  le32(28, uint32_t(size - 32));
  le32(32, 0xABCD5432);  // app descriptor magic
  for (size_t i = 0; i < project.size() && i < 32; ++i) {
    v[80 + i] = uint8_t(project[i]);
  }
  for (size_t i = 256; i < size; ++i) v[i] = uint8_t(i * 7u + 3u);
  return v;
}

// Builds a request; defaults follow the SPA (X-E4M and JSON content type
// on everything but GET).
struct Req {
  api::Method method = api::Method::Get;
  std::string path;
  std::string query;
  std::string cookie;
  std::string xe4m;
  std::string ctype;
  std::string clen;
  std::string body;
  api::Interface iface = api::Interface::Sta;
  std::string peer = "192.168.4.2";

  Req& from(std::string p) {
    peer = std::move(p);
    return *this;
  }
  Req& session(const std::string& token) {
    cookie = "sid=" + token;
    return *this;
  }
  Req& ap() {
    iface = api::Interface::Ap;
    return *this;
  }
  Req& no_csrf() {
    xe4m.clear();
    return *this;
  }
  Req& type(std::string t) {
    ctype = std::move(t);
    return *this;
  }
  Req& length(std::string l) {
    clen = std::move(l);
    return *this;
  }
  Req& q(std::string s) {
    query = std::move(s);
    return *this;
  }
  api::Request view() const {
    api::Request r;
    r.method = method;
    r.path = path;
    r.query = query;
    r.cookie = cookie;
    r.x_e4m = xe4m;
    r.content_type = ctype;
    r.content_length = clen;
    r.body = body;
    r.iface = iface;
    r.peer = peer;
    return r;
  }
};

inline Req make(api::Method m, std::string path, std::string body) {
  Req r;
  r.method = m;
  r.path = std::move(path);
  r.body = std::move(body);
  if (m != api::Method::Get) {
    r.xe4m = "1";
    r.ctype = "application/json";
  }
  r.clen = r.body.empty() && m == api::Method::Get
               ? std::string()
               : std::to_string(r.body.size());
  return r;
}
inline Req get(std::string path, std::string query = "") {
  Req r = make(api::Method::Get, std::move(path), "");
  r.query = std::move(query);
  return r;
}
inline Req post(std::string path, std::string body = "") {
  return make(api::Method::Post, std::move(path), std::move(body));
}
inline Req put(std::string path, std::string body = "") {
  return make(api::Method::Put, std::move(path), std::move(body));
}

struct Reply {
  api::Outcome out;
  uint16_t status = 0;
  api::ContentType ctype = api::ContentType::None;
  api::CacheControl cache = api::CacheControl::NoStore;
  std::string body;
  std::string location;
  std::string allow;
  std::string set_cookie;
  std::string asset_path;  // a copy: Outcome views die with the request
  uint32_t retry_after = 0;

  // Parses the body; false when it is not one valid JSON document.
  bool parses() const {
    json::Document d;
    return d.parse(body).ok();
  }
  std::string str(std::string_view key) const {
    json::Document d;
    if (!d.parse(body).ok()) return "<unparsable>";
    char buf[256];
    const auto v = d.root().get(key);
    if (!v.is_string()) return "";
    v.unescape(buf, sizeof buf);
    return buf;
  }
  std::string err() const { return str("error"); }
  std::string field() const { return str("field"); }
  bool has(std::string_view key) const {
    json::Document d;
    return d.parse(body).ok() && d.root().get(key).valid();
  }
};

struct Rig {
  explicit Rig(bool with_admin = true)
      : system(clock),
        ota_writer(256 * 1024),
        ota(ota_writer, ota_sink, clock, system, &log, kProject,
            ota::kChipIdEsp32S3),
        settings(store, &changes, settings::DeviceContext{}),
        sessions(random),
        api(api::ApiDeps{clock, sessions, guard, crypto, random, settings,
                         setup, wifi, logs, debug, system, state,
                         api::product_routes(product), &ca, &ota, &log, api::BuildInfo{"1.2.3", "en", kProject}}) {
    if (with_admin) set_admin();
    clock.advance_us(100 * kSec);
  }

  void set_admin() {
    const auto& rec = admin_record();
    const settings::AuthPatch p{rec.data(), rec.size()};
    settings.update(p);
    changes.calls.clear();
    store_writes_base = store.writes();
  }

  // A live session, as login would have created it.
  std::string new_session() {
    const auto t = sessions.create(clock.now_us());
    sessions_base = sessions.size();  // the test's own sessions are not effects
    return std::string(t->view());
  }

  // Every reply and every audit line is scanned for the secrets in play.
  void check_no_secrets(const Reply& out) const {
    auto absent = [](const std::string& hay, const std::string& needle) {
      TEST_ASSERT_TRUE_MESSAGE(hay.find(needle) == std::string::npos,
                               needle.c_str());
    };
    for (const std::string& sec : secrets) {
      absent(out.body, sec);
      absent(out.set_cookie, sec);
      absent(out.location, sec);
      for (const auto& e : log.entries) absent(e.text, sec);
    }
  }

  // Invariants every reply must satisfy, whatever the request was.
  static void check_reply_shape(const Reply& out) {
    if (out.out.action != api::Action::Respond) {
      TEST_ASSERT_EQUAL_UINT16(0, out.status);
      return;
    }
    const uint16_t ok[] = {200, 202, 204, 302, 400, 401, 403, 404,
                           405, 409, 413, 429, 500, 503};
    bool known = false;
    for (uint16_t s : ok) known |= s == out.status;
    TEST_ASSERT_TRUE_MESSAGE(known, "status outside the documented set");
    if (out.status == 204 || out.status == 302) {
      TEST_ASSERT_TRUE(out.body.empty());
    }
    if (out.status == 302) TEST_ASSERT_FALSE(out.location.empty());
    if (out.status == 405) TEST_ASSERT_FALSE(out.allow.empty());
    if (out.status == 429) TEST_ASSERT_TRUE(out.retry_after > 0);
    if (out.status != 429) TEST_ASSERT_EQUAL_UINT32(0, out.retry_after);
    if (!out.body.empty()) {
      TEST_ASSERT_TRUE(out.ctype == api::ContentType::Json);
      json::BasicDocument<160> d;
      const json::ParseLimits big{160, 6, 4096};
      TEST_ASSERT_TRUE_MESSAGE(d.parse(out.body, big).ok(), out.body.c_str());
      const json::Value e = d.root().get("error");
      if (e.valid()) {
        bool found = false;
        for (api::Err code : api::kAllErrors) {
          if (e.equals(api::info(code).code)) {
            found = true;
            TEST_ASSERT_EQUAL_UINT16(api::info(code).status, out.status);
          }
        }
        TEST_ASSERT_TRUE_MESSAGE(found, out.body.c_str());
        // A reply carries an error or a payload, never a half of each.
        TEST_ASSERT_TRUE(out.status >= 400);
      }
    }
    if (out.status >= 400) TEST_ASSERT_TRUE(out.has("error"));
    TEST_ASSERT_TRUE(out.cache == api::CacheControl::NoStore);
  }

  Reply send(const Req& r) {
    api::Response resp;
    Reply out;
    out.out = api.handle(r.view(), resp);
    out.asset_path = std::string(out.out.asset.path);
    out.out.asset.path = {};
    out.status = resp.status;
    out.ctype = resp.content_type;
    out.cache = resp.cache;
    out.body = std::string(resp.body());
    out.location = std::string(resp.location);
    out.allow = std::string(resp.allow);
    out.set_cookie = std::string(resp.set_cookie.view());
    out.retry_after = resp.retry_after_s;
    last_resp_len = resp.body_len;
    check_no_secrets(out);
    check_reply_shape(out);
    return out;
  }

  // True when nothing observable changed since the rig was built.
  bool untouched() const {
    return store.writes() == store_writes_base && changes.count() == 0 &&
           commands.total() == 0 && system.calls() == 0 &&
           setup.saved.empty() && wifi.start_calls == 0 &&
           debug.apply_calls == 0 && ota_writer.begin_calls == 0 &&
           ota_writer.write_calls == 0 && ca.calls == 0 && sessions.size() == sessions_base;
  }

  fakes::FakeClock clock;
  fakes::FakeStore store;
  fakes::RecordingSink changes;
  fakes::ApiFastCrypto soft_crypto;
  auth::fakes::CountingCrypto crypto{soft_crypto};
  auth::fakes::FakeRandom random{99};
  auth::LoginGuard guard;
  fakes::ApiFakeSetup setup;
  fakes::ApiFakeWifi wifi;
  fakes::ApiFakeLogs logs;
  fakes::ApiFakeDebug debug;
  fakes::ApiFakeSystem system;
  fakes::ApiFakeLog log;
  fakes::ApiFakeState state;
  fakes::ApiFakeCommands commands;
  fakes::ApiFakeCa ca;
  fakes::OtaFakeWriter ota_writer;
  fakes::OtaFakeSink ota_sink;
  api::OtaUpload ota;
  settings::Settings settings;
  api::ProductCtx product{&state, &commands, &settings};
  auth::SessionTable sessions;
  api::Api api;
  std::vector<std::string> secrets{kAdminPassword};
  unsigned store_writes_base = 0;
  size_t sessions_base = 0;
  size_t last_resp_len = 0;
};

}  // namespace apitest
