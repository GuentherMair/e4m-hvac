#include "e4m/api/platform_routes.hpp"

#include <cstring>

#include "e4m/api/config_engine.hpp"
#include "e4m/api/platform_state.hpp"
#include "e4m/auth/ct.hpp"
#include "e4m/auth/password.hpp"
#include "e4m/net/naming.hpp"
#include "e4m/system/reboot.hpp"
#include "e4m/units/local_time.hpp"

namespace e4m::api {
namespace {

PlatformCtx& ctx(const HandlerArgs& a) {
  return *static_cast<PlatformCtx*>(a.ctx);
}

void note(PlatformCtx& c, LogLevel level, std::string_view text) {
  if (c.log != nullptr) c.log->line(level, text);
}

// One audit line from fixed words and the source address; truncates.
class AuditLine {
 public:
  AuditLine& add(std::string_view s) {
    const size_t room = sizeof buf_ - n_;
    const size_t k = s.size() < room ? s.size() : room;
    if (k != 0) std::memcpy(buf_ + n_, s.data(), k);
    n_ += k;
    return *this;
  }
  AuditLine& from(const Request& req) {
    return add(" from ").add(req.peer.empty() ? "unknown" : req.peer);
  }
  std::string_view view() const { return {buf_, n_}; }

 private:
  char buf_[128];
  size_t n_ = 0;
};

// Decoded secret text, wiped on every exit path.
template <size_t N>
struct SecretBuf {
  char data[N] = {};
  ~SecretBuf() { auth::secure_zero(data, sizeof data); }
};

std::optional<auth::PasswordRecord> stored_record(PlatformCtx& c) {
  const settings::AuthRecord& rec = c.settings->auth();
  if (rec.len == 0) return std::nullopt;
  return auth::deserialize(rec.data.data(), rec.len);
}

// A record that is stored but unusable, or one the net side could not load.
bool auth_fault(PlatformCtx& c) {
  return c.setup->auth_fault() ||
         (c.settings->auth().len != 0 && !stored_record(c));
}

// The stored record as it was when `seen` was read (same bytes).
bool same_record(PlatformCtx& c, const auth::PasswordRecord& seen) {
  const auto now = stored_record(c);
  return now && now->salt == seen.salt && now->hash == seen.hash &&
         now->iterations == seen.iterations;
}

// --- hello ------------------------------------------------------------------

void hello_get(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  auto w = r.json_writer();
  w.begin_object();
  w.key("name").value(c.settings->net().hostname.view());
  w.key("fw").value(c.build.fw);
  w.key("setup").value(a.caller.setup_active &&
                       a.caller.iface == Interface::Ap);
  w.key("auth_required").value(!a.caller.session_valid);
  w.key("admin_set").value(stored_record(c).has_value());
  w.key("auth_fault").value(auth_fault(c));
  w.key("lang").value(c.build.lang);
  w.end_object();
  respond_json(r, 200, w);
}

// --- login / logout / password ---------------------------------------------

// Gates run before the body is read, see Router::admit.
bool login_gate(const HandlerArgs& a, Response& r) {
  const auth::LoginCheck lc =
      ctx(a).guard->check(a.req.peer, a.caller.now_us);
  if (lc.allowed) return false;
  r.retry_after_s = lc.retry_after_s;
  respond_error(r, Err::Locked);
  return true;
}

bool setup_gate(const HandlerArgs& a, Response& r) {
  const uint32_t wait = ctx(a).setup_limiter.wait_s(a.caller.now_us);
  if (wait == 0) return false;
  r.retry_after_s = wait;
  respond_error(r, Err::Locked);
  return true;
}

// Counts a failed password check and logs it with the lock it caused. Lock
// lines are throttled on their own, so a burst cannot hide that it locked.
void failed_check(PlatformCtx& c, const HandlerArgs& a,
                  std::string_view what) {
  const auth::LockoutEffect e =
      c.guard->on_failure(a.req.peer, a.caller.now_us);
  LineThrottle& gap = e.source || e.global ? c.lock_lines : c.failure_lines;
  if (!gap.allow(a.caller.now_us)) return;
  AuditLine line;
  line.add(what).from(a.req);
  if (e.source && e.global) {
    line.add(", source and global lock");
  } else if (e.source) {
    line.add(", source lock");
  } else if (e.global) {
    line.add(", global lock");
  }
  note(c, LogLevel::Warn, line.view());
}

void login_post(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  json::Document doc;
  if (!parse_json_object(a.req, doc, r)) return;

  SecretBuf<auth::kMaxPasswordLen + 1> pw;
  std::string_view pass;
  const Get g =
      get_string(doc.root(), "password", pw.data, sizeof pw.data, pass);
  if (g == Get::Absent || g == Get::WrongType) {
    respond_error(r, Err::Invalid, "password");
    return;
  }
  const auto record = stored_record(c);
  if (!record) {  // first boot: nothing to guess, nothing to count
    respond_error(r, Err::Auth);
    return;
  }
  // Too long to be a password: still a (counted) failed attempt. The key
  // derivation runs on a copy of the record, without the locks.
  bool verified = false;
  if (g == Get::Ok) {
    UnlockScope unlocked(c.locks);
    verified = auth::verify(*record, pass, *c.crypto);
  }
  if (!verified) {
    failed_check(c, a, "login failed");
    respond_error(r, Err::Auth);
    return;
  }
  c.guard->on_success(a.req.peer);
  const auto token = c.sessions->create(a.caller.now_us);
  const auto cookie =
      token ? auth::build_set_cookie(token->view()) : std::nullopt;
  if (!cookie) {
    respond_error(r, Err::NotReady);
    return;
  }
  r.set_cookie = *cookie;
  respond_empty(r, 204);
}

void logout_post(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  if (a.caller.token) c.sessions->revoke(a.caller.token->view());
  r.set_cookie = auth::build_clear_cookie();
  respond_empty(r, 204);
}

void password_put(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  json::Document doc;
  if (!parse_json_object(a.req, doc, r)) return;

  SecretBuf<auth::kMaxPasswordLen + 1> cur_buf;
  SecretBuf<auth::kMaxPasswordLen + 1> new_buf;
  std::string_view cur, next;
  const Get gc = get_string(doc.root(), "current", cur_buf.data,
                            sizeof cur_buf.data, cur);
  if (gc == Get::Absent || gc == Get::WrongType) {
    respond_error(r, Err::Invalid, "current");
    return;
  }
  const Get gn =
      get_string(doc.root(), "new", new_buf.data, sizeof new_buf.data, next);
  if (gn == Get::Absent || gn == Get::WrongType) {
    respond_error(r, Err::Invalid, "new");
    return;
  }
  const auto record = stored_record(c);
  if (!record) {
    respond_error(r, Err::Forbidden, "current");
    return;
  }
  bool current_ok = false;
  if (gc == Get::Ok) {
    UnlockScope unlocked(c.locks);
    current_ok = auth::verify(*record, cur, *c.crypto);
  }
  if (!current_ok) {
    failed_check(c, a, "password change refused");
    respond_error(r, Err::Forbidden, "current");
    return;
  }
  c.guard->on_success(a.req.peer);
  if (gn == Get::TooLong) {
    respond_error(r, Err::Length, "new");
    return;
  }
  switch (auth::check_password_policy(next)) {
    case auth::PolicyResult::Ok: break;
    case auth::PolicyResult::TooShort:
    case auth::PolicyResult::TooLong:
      respond_error(r, Err::Length, "new");
      return;
    case auth::PolicyResult::BadChars:
      respond_error(r, Err::Format, "new");
      return;
  }
  std::optional<auth::PasswordRecord> fresh;
  {
    UnlockScope unlocked(c.locks);
    fresh = auth::make_record(next, *c.crypto, *c.random);
  }
  if (!fresh) {
    respond_error(r, Err::Internal);
    return;
  }
  // Somebody changed the password while the locks were off: do not overwrite.
  if (!same_record(c, *record)) {
    respond_error(r, Err::Busy);
    return;
  }
  const auto bytes = auth::serialize(*fresh);
  const settings::Result res =
      c.settings->update(settings::AuthPatch{bytes.data(), bytes.size()});
  if (!settings_ok(res, r)) return;
  if (a.caller.token) c.sessions->revoke_all_except(a.caller.token->view());
  note(c, LogLevel::Info, "admin password changed");
  respond_empty(r, 204);
}

// --- net / mqtt config ------------------------------------------------------

struct NetConfig {
  using Codec = settings::NetCodec;

  static bool parse(const json::Value& o, Scratch& s, Codec::Patch& p,
                    Fail& f) {
    return read_opt_string(o, "hostname", s, p.hostname, f) &&
           read_opt_string(o, "ssid", s, p.ssid, f) &&
           read_opt_string(o, "psk", s, p.psk, f) &&
           read_flag(o, "clear_psk", p.clear_psk, f) &&
           read_opt_string(o, "ntp_server", s, p.ntp_server, f) &&
           read_opt_int32(o, "tz_offset_min", p.tz_offset_min, f) &&
           read_opt_token(o, "tz_dst", s, units::parse_dst, p.tz_dst, f) &&
           read_opt_bool(o, "public_state", p.public_state, f) &&
           read_opt_bool(o, "clock_12h", p.clock_12h, f);
  }

  static void write(json::Writer& w, const settings::NetPublic& v) {
    w.begin_object();
    w.key("hostname").value(v.hostname.view());
    w.key("ssid").value(v.ssid.view());
    w.key("psk_set").value(v.psk_set);
    w.key("ntp_server").value(v.ntp_server.view());
    w.key("tz_offset_min").value(static_cast<int64_t>(v.tz_offset_min));
    w.key("tz_dst").value(
        units::dst_token(static_cast<units::Dst>(v.tz_dst)));
    w.key("public_state").value(v.public_state);
    w.key("clock_12h").value(v.clock_12h);
    w.end_object();
  }
};

struct MqttConfig {
  using Codec = settings::MqttCodec;

  static bool parse(const json::Value& o, Scratch& s, Codec::Patch& p,
                    Fail& f) {
    return read_opt_string(o, "host", s, p.host, f) &&
           read_opt_int32(o, "port", p.port, f) &&
           read_opt_string(o, "user", s, p.user, f) &&
           read_opt_string(o, "password", s, p.password, f) &&
           read_flag(o, "clear_password", p.clear_password, f) &&
           read_opt_string(o, "base_topic", s, p.base_topic, f) &&
           read_opt_bool(o, "discovery", p.discovery, f) &&
           read_opt_string(o, "discovery_prefix", s, p.discovery_prefix, f) &&
           read_opt_int32(o, "env_interval_s", p.env_interval_s, f);
  }

  static void write(json::Writer& w, const settings::MqttPublic& v) {
    w.begin_object();
    w.key("host").value(v.host.view());
    w.key("port").value(static_cast<uint64_t>(v.port));
    w.key("user").value(v.user.view());
    w.key("password_set").value(v.password_set);
    w.key("base_topic").value(v.base_topic.view());
    w.key("discovery").value(v.discovery);
    w.key("discovery_prefix").value(v.discovery_prefix.view());
    w.key("env_interval_s").value(static_cast<uint64_t>(v.env_interval_s));
    w.end_object();
  }
};

void net_get(const HandlerArgs& a, Response& r) {
  config_get<NetConfig>(*ctx(a).settings, r);
}
void net_put(const HandlerArgs& a, Response& r) {
  config_put<NetConfig>(*ctx(a).settings, a.req, r);
}
void mqtt_get(const HandlerArgs& a, Response& r) {
  config_get<MqttConfig>(*ctx(a).settings, r);
}
void mqtt_put(const HandlerArgs& a, Response& r) {
  config_put<MqttConfig>(*ctx(a).settings, a.req, r);
}

// --- wifi scan / setup ------------------------------------------------------

void scan_get(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  bool scanning = c.wifi->running();
  if (!scanning && c.scan_limiter.try_start(a.caller.now_us)) {
    if (!c.wifi->start()) {
      c.scan_limiter.reset();
      respond_error(r, Err::NotReady);
      return;
    }
    scanning = true;
  }
  net::RawScanEntry raw[IWifiScan::kRawMax];
  const size_t n = c.wifi->results(raw, IWifiScan::kRawMax);
  const net::ScanResult found = net::process_scan(raw, n);
  auto w = r.json_writer();
  w.begin_object();
  w.key("scanning").value(scanning);
  w.key("aps").begin_array();
  for (size_t i = 0; i < found.count; ++i) {
    const net::ScanEntry& e = found.items[i];
    w.begin_object();
    w.key("ssid").value(e.ssid.view());
    w.key("rssi").value(static_cast<int64_t>(e.rssi));
    w.key("secure").value(e.secure);
    w.end_object();
  }
  w.end_array();
  w.end_object();
  respond_json(r, 200, w);
}

// Required string of the setup body; the reply is written on failure.
bool need_string(const json::Value& o, const char* key, char* buf, size_t cap,
                 std::string_view& out, Response& r) {
  const Get g = get_string(o, key, buf, cap, out);
  if (g == Get::Ok) return true;
  respond_error(r, err_of(g), key);
  return false;
}

void setup_post(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  // The one unauthenticated write: counted before any parsing or hashing.
  // setup_gate has already refused a full window.
  c.setup_limiter.acquire(a.caller.now_us);
  json::Document doc;
  if (!parse_json_object(a.req, doc, r)) return;
  const json::Value o = doc.root();

  char ssid_buf[settings::kSsidMax + 1];
  SecretBuf<settings::kPskMax + 1> psk_buf;
  char host_buf[settings::kHostnameMax + 1];
  SecretBuf<auth::kMaxPasswordLen + 1> admin_buf;
  std::string_view ssid, psk, hostname, admin;

  if (!need_string(o, "ssid", ssid_buf, sizeof ssid_buf, ssid, r)) return;
  if (!need_string(o, "psk", psk_buf.data, sizeof psk_buf.data, psk, r)) return;
  bool has_host = false;
  const Get gh = get_string(o, "hostname", host_buf, sizeof host_buf, hostname);
  if (gh == Get::Ok) {
    has_host = true;
  } else if (gh != Get::Absent) {
    respond_error(r, err_of(gh), "hostname");
    return;
  }
  // An unusable record counts as none: the button-opened setup repairs it.
  const bool password_exists = stored_record(c).has_value();
  bool has_admin = false;
  const Get ga = get_string(o, "admin_password", admin_buf.data,
                            sizeof admin_buf.data, admin);
  if (ga == Get::Ok) {
    has_admin = true;
  } else if (ga != Get::Absent) {
    respond_error(r, err_of(ga), "admin_password");
    return;
  }
  if (!password_exists && !has_admin) {
    respond_error(r, Err::Invalid, "admin_password");
    return;
  }
  if (password_exists && has_admin) {  // use PUT /api/auth/password
    respond_error(r, Err::Cross, "admin_password");
    return;
  }

  // Everything is checked before anything is stored.
  if (ssid.empty()) {
    respond_error(r, Err::Invalid, "ssid");
    return;
  }
  if (!net::is_valid_sta_ssid(ssid)) {
    respond_error(r, Err::Format, "ssid");
    return;
  }
  settings::NetPatch patch;
  patch.ssid = ssid;
  patch.psk = psk;
  if (has_host) patch.hostname = hostname;
  settings::Errors errs;
  settings::NetCodec::validate(c.settings->net(), patch, errs);
  if (!errs.empty()) {
    respond_error(r, from_settings(errs[0].code), errs[0].field);
    return;
  }
  if (has_admin) {
    switch (auth::check_password_policy(admin)) {
      case auth::PolicyResult::Ok: break;
      case auth::PolicyResult::TooShort:
      case auth::PolicyResult::TooLong:
        respond_error(r, Err::Length, "admin_password");
        return;
      case auth::PolicyResult::BadChars:
        respond_error(r, Err::Format, "admin_password");
        return;
    }
  }

  std::optional<auth::PasswordRecord> fresh;
  if (has_admin) {
    {
      UnlockScope unlocked(c.locks);
      fresh = auth::make_record(admin, *c.crypto, *c.random);
    }
    if (!fresh) {
      respond_error(r, Err::Internal);
      return;
    }
    // The locks were off: the window or the password may have changed.
    if (!c.setup->setup_active()) {
      respond_error(r, Err::Forbidden);
      return;
    }
    if (stored_record(c).has_value() != password_exists) {
      respond_error(r, Err::Busy);
      return;
    }
  }
  if (!settings_ok(c.settings->update(patch), r)) return;
  if (fresh) {
    const auto bytes = auth::serialize(*fresh);
    if (!settings_ok(c.settings->update(
                         settings::AuthPatch{bytes.data(), bytes.size()}),
                     r)) {
      return;
    }
  }
  c.setup->on_setup_saved(net::NetConfig{ssid, psk, true});
  respond_ok(r, 202);
}

// --- log / debug ------------------------------------------------------------

// Worst case JSON of one line: 160 control bytes at 6 bytes each plus the
// keys, a 10 digit seq and a 20 digit time.
constexpr size_t kLogLineWorst = 1100;
constexpr size_t kLogEnvelope = 48;  // {"seq":N,"lines": and the closing }

class LogCollector final : public ILogVisitor {
 public:
  explicit LogCollector(json::Writer& w) : w_(w) {}

  void on_line(const LogLine& line) override {
    if (full_) return;
    if (w_.size() + kLogLineWorst + kLogEnvelope > w_.capacity()) {
      full_ = true;
      return;
    }
    write_log_line(w_, line);
    last_seq_ = line.seq;
    ++count_;
  }
  size_t count() const { return count_; }
  uint32_t last_seq() const { return last_seq_; }

 private:
  json::Writer& w_;
  bool full_ = false;
  size_t count_ = 0;
  uint32_t last_seq_ = 0;
};

size_t append_u32(char* out, uint32_t v) {
  char tmp[10];
  size_t n = 0;
  do {
    tmp[n++] = static_cast<char>('0' + v % 10);
    v /= 10;
  } while (v != 0);
  for (size_t i = 0; i < n; ++i) out[i] = tmp[n - 1 - i];
  return n;
}

void log_get(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  uint32_t since = 0;
  if (a.req.query.size() > kMaxQueryLen) {
    respond_error(r, Err::Length, "since");
    return;
  }
  if (query_u32(a.req.query, "since", since) == QueryU32::Bad) {
    respond_error(r, Err::Format, "since");
    return;
  }
  const uint32_t newest = c.logs->newest_seq();
  // A cursor ahead of the ring means the device restarted: start over.
  if (static_cast<int32_t>(since - newest) > 0) since = 0;

  // Pass 1 writes the array at the start of the buffer, then the envelope
  // is put in front of it (the seq is only known after the lines).
  auto w = r.json_writer();
  w.begin_array();
  LogCollector collector(w);
  c.logs->snapshot(since, collector);
  w.end_array();
  if (!w.complete()) {
    respond_error(r, Err::Internal);
    return;
  }
  const size_t lines_len = w.size();
  const uint32_t seq = collector.count() > 0 ? collector.last_seq() : newest;
  char head[32];
  size_t h = 0;
  std::memcpy(head, "{\"seq\":", 7);
  h = 7;
  h += append_u32(head + h, seq);
  std::memcpy(head + h, ",\"lines\":", 9);
  h += 9;
  char* buf = r.body_buf.data();
  if (h + lines_len + 2 > r.body_buf.size()) {
    respond_error(r, Err::Internal);
    return;
  }
  std::memmove(buf + h, buf, lines_len);
  std::memcpy(buf, head, h);
  buf[h + lines_len] = '}';
  buf[h + lines_len + 1] = '\0';
  r.status = 200;
  r.content_type = ContentType::Json;
  r.body_len = h + lines_len + 1;
}

std::optional<LogLevel> parse_log_level(std::string_view s) {
  char lower[8];
  if (s.empty() || s.size() >= sizeof lower) return std::nullopt;
  for (size_t i = 0; i < s.size(); ++i) {
    const char ch = s[i];
    lower[i] = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + 32) : ch;
  }
  const std::string_view t(lower, s.size());
  for (LogLevel l : {LogLevel::Error, LogLevel::Warn, LogLevel::Info,
                     LogLevel::Debug}) {
    if (t == log_level_token(l)) return l;
  }
  return std::nullopt;
}

void debug_put(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  json::Document doc;
  if (!parse_json_object(a.req, doc, r)) return;
  DebugPatch patch;
  Fail fail;
  if (!read_opt_bool(doc.root(), "mqtt_log", patch.mqtt_log, fail) ||
      !read_opt_bool(doc.root(), "packets", patch.packets, fail)) {
    respond_error(r, fail.err, fail.field);
    return;
  }
  char buf[16];
  std::string_view lv;
  const Get g = get_string(doc.root(), "log_level", buf, sizeof buf, lv);
  if (g == Get::Ok) {
    patch.log_level = parse_log_level(lv);
    if (!patch.log_level) {
      respond_error(r, Err::Invalid, "log_level");
      return;
    }
  } else if (g != Get::Absent) {
    respond_error(r, Err::Invalid, "log_level");
    return;
  }
  if (patch.mqtt_log || patch.packets || patch.log_level) {
    c.debug->apply(patch);
  }
  const DebugState st = c.debug->state();
  auto w = r.json_writer();
  w.begin_object();
  w.key("mqtt_log").value(st.mqtt_log);
  w.key("packets").value(st.packets);
  w.key("log_level").value(log_level_token(st.log_level));
  w.end_object();
  respond_json(r, 200, w);
}

// --- ota / reboot / factory reset ------------------------------------------

void ota_precheck(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  if (c.ota == nullptr) {
    respond_error(r, Err::NotReady);
  } else if (!c.ota->ready()) {
    respond_error(r, Err::Busy);
  }
}

void reboot_post(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  note(c, LogLevel::Info, "reboot requested");
  c.system->request_reboot(RebootReason::User,
                           system::RebootCoordinator::kMinDelayUs);
  respond_ok(r, 202);
}

void factory_reset_post(const HandlerArgs& a, Response& r) {
  PlatformCtx& c = ctx(a);
  json::Document doc;
  if (!parse_json_object(a.req, doc, r)) return;
  char buf[16];
  std::string_view confirm;
  const Get g = get_string(doc.root(), "confirm", buf, sizeof buf, confirm);
  if (g != Get::Ok || confirm != "reset") {
    respond_error(r, Err::Invalid, "confirm");
    return;
  }
  note(c, LogLevel::Warn, "factory reset requested");
  c.system->request_factory_reset();
  respond_ok(r, 202);
}

constexpr Route kRoutes[] = {
    {Method::Get, "/", AuthClass::None, RouteKind::Asset, BodyMode::None,
     nullptr},
    {Method::Get, "/assets/*", AuthClass::None, RouteKind::Asset,
     BodyMode::None, nullptr},
    {Method::Get, "/api/hello", AuthClass::None, RouteKind::Handler,
     BodyMode::None, &hello_get},
    {Method::Post, "/api/login", AuthClass::None, RouteKind::Handler,
     BodyMode::Json, &login_post, &login_gate},
    {Method::Post, "/api/logout", AuthClass::Session, RouteKind::Handler,
     BodyMode::JsonOptional, &logout_post},
    {Method::Get, "/api/events", AuthClass::Session, RouteKind::EventStream,
     BodyMode::None, nullptr},
    {Method::Get, "/api/config/net", AuthClass::Session, RouteKind::Handler,
     BodyMode::None, &net_get},
    {Method::Put, "/api/config/net", AuthClass::Session, RouteKind::Handler,
     BodyMode::Json, &net_put},
    {Method::Get, "/api/config/mqtt", AuthClass::Session, RouteKind::Handler,
     BodyMode::None, &mqtt_get},
    {Method::Put, "/api/config/mqtt", AuthClass::Session, RouteKind::Handler,
     BodyMode::Json, &mqtt_put},
    {Method::Put, "/api/auth/password", AuthClass::Session,
     RouteKind::Handler, BodyMode::Json, &password_put, &login_gate},
    {Method::Get, "/api/wifi/scan", AuthClass::Setup, RouteKind::Handler,
     BodyMode::None, &scan_get},
    {Method::Post, "/api/setup", AuthClass::Setup, RouteKind::Handler,
     BodyMode::Json, &setup_post, &setup_gate},
    {Method::Get, "/api/log", AuthClass::Session, RouteKind::Handler,
     BodyMode::None, &log_get},
    {Method::Put, "/api/debug", AuthClass::Session, RouteKind::Handler,
     BodyMode::Json, &debug_put},
    {Method::Post, "/api/ota", AuthClass::Session, RouteKind::OtaUpload,
     BodyMode::Stream, &ota_precheck},
    {Method::Post, "/api/reboot", AuthClass::Session, RouteKind::Handler,
     BodyMode::JsonOptional, &reboot_post},
    {Method::Post, "/api/factory-reset", AuthClass::Session,
     RouteKind::Handler, BodyMode::Json, &factory_reset_post},
};

}  // namespace

RouteGroup platform_routes(PlatformCtx& c) {
  return RouteGroup{kRoutes, sizeof kRoutes / sizeof kRoutes[0], &c};
}

void lift_lockouts(PlatformCtx& c) {
  c.guard->clear();
  c.setup_limiter.clear();
  note(c, LogLevel::Info, "lockouts cleared (button)");
}

void audit_setup(PlatformCtx& c, const Request& req, const Response& resp) {
  if (req.method != Method::Post || req.path != "/api/setup") return;
  AuditLine line;
  if (resp.status == 202) {
    line.add("setup accepted").from(req);
    note(c, LogLevel::Info, line.view());
    return;
  }
  if (!c.setup_refusals.allow(c.clock->now_us())) return;
  line.add("setup refused: ").add(resp.error);
  if (!resp.error_field.empty()) line.add(" ").add(resp.error_field);
  line.from(req);
  note(c, LogLevel::Warn, line.view());
}

}  // namespace e4m::api
