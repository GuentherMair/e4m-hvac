#include <atomic>
#include <cerrno>
#include <cstring>

#include "adapters.hpp"
#include "api_internal.hpp"
#include "e4m/api/http_glue.hpp"
#include "e4m/api/json_util.hpp"
#include "e4m/api/request_guard.hpp"
#include "e4m/auth/ct.hpp"
#include "e4m/rtos.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include <sys/time.h>

// esp_http_server adapter. All requests run on the single httpd task, so the
// request scratch below is plain static storage; Api::handle additionally
// runs under the api mutex because the SSE task shares the session table.
namespace e4m::api::detail {
namespace {

const char* const kTag = "api_http";

constexpr size_t kBufBytes = kMaxBodyBytes;  // JSON body, or one OTA chunk
// One stalled read; budgets bound the rest.
constexpr int kRecvTimeoutS = kRecvWaitUs / 1'000'000;
constexpr int kSendTimeoutS = 2;
constexpr uint64_t kWatchdogPeriodUs = 1'000'000;

uint8_t g_buf[kBufBytes];
Response g_resp;  // about 4.3 KB: never on the httpd stack

// Header copies and response header values. httpd keeps the POINTERS until
// the response is sent, so everything lives in static storage.
char g_cookie[1025];  // a long Cookie header must not cut `sid` off
char g_ctype[65];
char g_xe4m[16];
char g_inm[80];
char g_te[32];
char g_clen[24];
char g_h_cookie[sizeof(auth::CookieLine::buf) + 1];
char g_h_location[100];
char g_h_allow[40];
char g_h_retry[12];
char g_h_etag[12];
char g_peer[kPeerTextMax];

// ---- request budget ----------------------------------------------------
// One slow peer must not hold the only httpd task. The decisions are
// api/core/request_guard; here are only the socket hooks and the timer.

portMUX_TYPE g_watch_mux = portMUX_INITIALIZER_UNLOCKED;
RequestWatch g_watch;  // under g_watch_mux
esp_timer_handle_t g_watchdog = nullptr;
std::atomic<int> g_stream_fds[kSseMaxClients];  // SSE sockets: no budget

uint64_t now_us() { return static_cast<uint64_t>(esp_timer_get_time()); }

bool is_stream_fd(int fd) {
  for (const auto& f : g_stream_fds) {
    if (f.load() == fd) return true;
  }
  return false;
}

// Same mapping as the httpd defaults, whose helpers are private.
int sock_error() {
  switch (errno) {
    case EAGAIN:
    case EINTR: return HTTPD_SOCK_ERR_TIMEOUT;
    case EINVAL:
    case EBADF:
    case EFAULT:
    case ENOTSOCK: return HTTPD_SOCK_ERR_INVALID;
    default: return HTTPD_SOCK_ERR_FAIL;
  }
}

// Every read and write of a request passes here first.
bool io_allowed(int fd) {
  const uint64_t t = now_us();
  portENTER_CRITICAL(&g_watch_mux);
  g_watch.activity(fd, t);
  const bool over = g_watch.over_budget(fd, t);
  portEXIT_CRITICAL(&g_watch_mux);
  return !over;
}

int recv_hook(httpd_handle_t, int fd, char* buf, size_t len, int flags) {
  if (buf == nullptr) return HTTPD_SOCK_ERR_INVALID;
  if (!io_allowed(fd)) return HTTPD_SOCK_ERR_FAIL;
  const int n = recv(fd, buf, len, flags);
  return n < 0 ? sock_error() : n;
}

// Replies leave in 1 KB slices: the budget is checked between slices.
int send_hook(httpd_handle_t, int fd, const char* buf, size_t len, int flags) {
  if (buf == nullptr) return HTTPD_SOCK_ERR_INVALID;
  if (!is_stream_fd(fd) && !io_allowed(fd)) return HTTPD_SOCK_ERR_FAIL;
  const int n = send(fd, buf, send_slice(len), flags);
  return n < 0 ? sock_error() : n;
}

void session_opened(int fd) {
  portENTER_CRITICAL(&g_watch_mux);
  g_watch.opened(fd);
  portEXIT_CRITICAL(&g_watch_mux);
}

esp_err_t on_session_open(httpd_handle_t hd, int fd) {
  session_opened(fd);
  if (httpd_sess_set_recv_override(hd, fd, &recv_hook) != ESP_OK ||
      httpd_sess_set_send_override(hd, fd, &send_hook) != ESP_OK) {
    return ESP_FAIL;  // never serve a socket without its budget
  }
  return ESP_OK;
}

void watchdog_tick(void*) {
  portENTER_CRITICAL(&g_watch_mux);
  const int fd = g_watch.overdue(now_us());
  portEXIT_CRITICAL(&g_watch_mux);
  if (fd >= 0) shutdown(fd, SHUT_RDWR);  // wakes the blocked read or write
}

void request_finished() {
  portENTER_CRITICAL(&g_watch_mux);
  g_watch.finished();
  portEXIT_CRITICAL(&g_watch_mux);
}

void request_exempt() {
  portENTER_CRITICAL(&g_watch_mux);
  g_watch.set_exempt(true);
  portEXIT_CRITICAL(&g_watch_mux);
}

struct Wipe {
  ~Wipe() {
    auth::secure_zero(g_buf, sizeof g_buf);
    auth::secure_zero(g_cookie, sizeof g_cookie);
  }
};

std::string_view header(httpd_req_t* r, const char* name, char* buf,
                        size_t cap) {
  if (httpd_req_get_hdr_value_len(r, name) == 0) return {};
  // A value longer than the buffer comes back cut, still NUL terminated.
  const esp_err_t e = httpd_req_get_hdr_value_str(r, name, buf, cap);
  if (e != ESP_OK && e != ESP_ERR_HTTPD_RESULT_TRUNC) return {};
  return std::string_view(buf, std::strlen(buf));
}

Method method_of(int m) {
  switch (m) {
    case HTTP_GET: return Method::Get;
    case HTTP_HEAD: return Method::Head;
    case HTTP_POST: return Method::Post;
    case HTTP_PUT: return Method::Put;
    case HTTP_DELETE: return Method::Delete;
    default: return Method::Other;
  }
}

// Which interface the request came in on, from the local address of its
// socket. The listener is dual stack, so IPv4 shows up v4-mapped.
Interface interface_of(httpd_req_t* r) {
  sockaddr_storage ss = {};
  socklen_t len = sizeof ss;
  if (getsockname(httpd_req_to_sockfd(r), reinterpret_cast<sockaddr*>(&ss),
                  &len) != 0) {
    return Interface::Sta;  // fail closed: never grant the setup routes
  }
  if (ss.ss_family == AF_INET) {
    const auto* a = reinterpret_cast<const sockaddr_in*>(&ss);
    return interface_for_local_ip(
        reinterpret_cast<const uint8_t*>(&a->sin_addr));
  }
  if (ss.ss_family == AF_INET6) {
    const auto* a = reinterpret_cast<const sockaddr_in6*>(&ss);
    return interface_for_local_ip6(
        reinterpret_cast<const uint8_t*>(&a->sin6_addr));
  }
  return Interface::Sta;
}

// Source address for the audit log; empty when the socket cannot tell.
std::string_view peer_of(httpd_req_t* r) {
  sockaddr_storage ss = {};
  socklen_t len = sizeof ss;
  if (getpeername(httpd_req_to_sockfd(r), reinterpret_cast<sockaddr*>(&ss),
                  &len) != 0) {
    return {};
  }
  size_t n = 0;
  if (ss.ss_family == AF_INET) {
    const auto* a = reinterpret_cast<const sockaddr_in*>(&ss);
    n = format_peer_ip4(reinterpret_cast<const uint8_t*>(&a->sin_addr),
                        g_peer);
  } else if (ss.ss_family == AF_INET6) {
    const auto* a = reinterpret_cast<const sockaddr_in6*>(&ss);
    n = format_peer_ip6(reinterpret_cast<const uint8_t*>(&a->sin6_addr),
                        g_peer);
  }
  return {g_peer, n};
}

void copy_cstr(char* dst, size_t cap, std::string_view s) {
  const size_t n = s.size() < cap - 1 ? s.size() : cap - 1;
  std::memcpy(dst, s.data(), n);
  dst[n] = '\0';
}

void set_recv_wait(int fd, uint64_t us) {
  timeval tv = {};
  tv.tv_sec = static_cast<time_t>(us / 1'000'000);
  tv.tv_usec = static_cast<suseconds_t>(us % 1'000'000);
  if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0) {
    ESP_LOGE(kTag, "receive timeout not set: errno %d", errno);
  }
}

void close_after(httpd_req_t* req) {
  const int fd = httpd_req_to_sockfd(req);
  // httpd drains the unread body next: its read must not wait the full 2 s.
  set_recv_wait(fd, kCloseDrainUs);
  portENTER_CRITICAL(&g_watch_mux);
  g_watch.closing(fd, now_us());
  portEXIT_CRITICAL(&g_watch_mux);
  httpd_sess_trigger_close(shared.server, fd);
}

esp_err_t send_response(httpd_req_t* req, const Response& r, bool head,
                        bool close) {
  // status_line() returns literals, so data() is NUL terminated.
  httpd_resp_set_status(req, status_line(r.status).data());
  if (r.content_type == ContentType::Json) {
    httpd_resp_set_type(req, "application/json");
  }
  httpd_resp_set_hdr(req, "Cache-Control",
                     r.cache == CacheControl::NoCache ? "no-cache"
                                                      : "no-store");
  for (const HeaderPair& h : kApiHeaders) {
    httpd_resp_set_hdr(req, h.name.data(), h.value.data());
  }
  if (!r.location.empty()) {
    copy_cstr(g_h_location, sizeof g_h_location, r.location);
    httpd_resp_set_hdr(req, "Location", g_h_location);
  }
  if (!r.allow.empty()) {
    copy_cstr(g_h_allow, sizeof g_h_allow, r.allow);
    httpd_resp_set_hdr(req, "Allow", g_h_allow);
  }
  if (r.retry_after_s != 0) {
    const size_t n = format_u64(r.retry_after_s, g_h_retry);
    g_h_retry[n] = '\0';
    httpd_resp_set_hdr(req, "Retry-After", g_h_retry);
  }
  if (r.set_cookie.len != 0) {
    copy_cstr(g_h_cookie, sizeof g_h_cookie, r.set_cookie.view());
    httpd_resp_set_hdr(req, "Set-Cookie", g_h_cookie);
  }
  if (close) httpd_resp_set_hdr(req, "Connection", "close");
  const std::string_view body = r.body();
  const esp_err_t e = (head || body.empty())
                          ? httpd_resp_send(req, nullptr, 0)
                          : httpd_resp_send(req, body.data(), body.size());
  if (close) close_after(req);
  return e;
}

esp_err_t send_error(httpd_req_t* req, Err e, bool close) {
  g_resp.reset();
  respond_error(g_resp, e);
  return send_response(req, g_resp, false, close);
}

esp_err_t send_asset(httpd_req_t* req, const AssetRequest& want, bool head) {
  const Asset* a = shared.pack.resolve(want);
  if (a == nullptr) return send_error(req, Err::NotFound, false);

  const EtagText tag = format_etag(a->etag);
  std::memcpy(g_h_etag, tag.buf.data(), sizeof g_h_etag - 1);
  g_h_etag[sizeof g_h_etag - 1] = '\0';
  httpd_resp_set_hdr(req, "ETag", g_h_etag);
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  for (const HeaderPair& h : kDocumentHeaders) {
    httpd_resp_set_hdr(req, h.name.data(), h.value.data());
  }

  const std::string_view inm = header(req, "If-None-Match", g_inm, sizeof g_inm);
  if (!inm.empty() && etag_matches(inm, a->etag)) {
    httpd_resp_set_status(req, "304 Not Modified");
    return httpd_resp_send(req, nullptr, 0);
  }
  const std::string_view type = content_type_of(a->type);
  // content_type_of() returns literals.
  httpd_resp_set_type(req, type.data());
  if (a->gzip) httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  if (head) return httpd_resp_send(req, nullptr, 0);
  return httpd_resp_send(req, reinterpret_cast<const char*>(a->data), a->size);
}

// `close`: a declared body was left unread. Closing only after the reply
// keeps the drain limit away from the asset's own writes.
esp_err_t serve_asset(httpd_req_t* req, const AssetRequest& want, bool head,
                      bool close) {
  if (close) httpd_resp_set_hdr(req, "Connection", "close");
  const esp_err_t e = send_asset(req, want, head);
  if (close) close_after(req);
  return e;
}

esp_err_t serve_events(httpd_req_t* req, const Outcome& out) {
  if (!out.session || !sse_open(req, *out.session)) {
    return send_error(req, Err::NotReady, false);
  }
  return ESP_OK;  // the SSE task owns the request now
}

// Reads exactly `len` bytes of the body into g_buf within `budget_us`. False:
// the connection is unusable (the reply, if any, was sent).
bool read_body(httpd_req_t* req, size_t len, uint64_t budget_us) {
  const int fd = httpd_req_to_sockfd(req);
  Deadline limit;
  limit.start(now_us(), budget_us);
  size_t got = 0;
  while (got < len) {
    const uint64_t left = limit.left_us(now_us());
    if (left == 0) {
      httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, nullptr);
      return false;
    }
    set_recv_wait(fd, recv_wait_us(left));  // a read must not outlast it
    const int n = httpd_req_recv(req, reinterpret_cast<char*>(g_buf) + got,
                                 len - got);
    if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;  // the deadline decides
    if (n <= 0) return false;
    got += static_cast<size_t>(n);
  }
  set_recv_wait(fd, kRecvWaitUs);  // the connection may serve more requests
  return true;
}

// POST /api/ota: the router authorised it and the precheck passed. Nothing of
// the body has been read yet.
esp_err_t run_ota(httpd_req_t* req, const Outcome& out) {
  OtaUpload* ota = shared.api->ota();
  if (ota == nullptr) return send_error(req, Err::NotReady, true);

  g_resp.reset();
  lock_api();
  const bool ok = ota->begin(out.content_length, g_resp);
  unlock_api();
  if (!ok) return send_response(req, g_resp, false, true);

  // The body may take minutes, but it has to keep moving.
  request_exempt();
  RateGuard rate;
  rate.start(now_us());
  const size_t total = req->content_len;
  size_t done = 0;
  while (done < total) {
    const size_t want = total - done < kBufBytes ? total - done : kBufBytes;
    const int r = httpd_req_recv(req, reinterpret_cast<char*>(g_buf), want);
    const bool stalled = r == HTTPD_SOCK_ERR_TIMEOUT;
    if (r > 0) rate.add(static_cast<size_t>(r));
    if ((r <= 0 && !stalled) || !rate.ok(now_us())) {
      lock_api();
      ota->abort();
      unlock_api();
      ESP_LOGW(kTag, "upload %s after %u bytes",
               stalled || r > 0 ? "too slow" : "connection lost",
               static_cast<unsigned>(done));
      return ESP_FAIL;  // httpd closes the session
    }
    if (stalled) continue;
    const size_t n = static_cast<size_t>(r);
    g_resp.reset();
    lock_api();
    const bool more = ota->feed(g_buf, n, g_resp);
    unlock_api();
    if (!more) return send_response(req, g_resp, false, true);
    done += n;
  }
  g_resp.reset();
  lock_api();
  ota->finish(g_resp);
  unlock_api();
  return send_response(req, g_resp, false, false);
}

// The handlers share the httpd stack: warn once when it gets tight.
void check_stack() {
  static bool warned = false;
  const UBaseType_t left = uxTaskGetStackHighWaterMark(nullptr);
  if (!warned && left < 1024) {
    warned = true;
    ESP_LOGW(kTag, "httpd stack low: %u bytes never used",
             static_cast<unsigned>(left));
  }
}

esp_err_t on_request(httpd_req_t* req) {
  Wipe wipe_on_exit;
  struct Done {
    ~Done() { request_finished(); }
  } done;
  struct StackProbe {
    ~StackProbe() { check_stack(); }
  } probe;
  g_resp.reset();

  Request r;
  r.method = method_of(req->method);
  const Target t = split_target(req->uri);
  r.path = t.path;
  r.query = t.query;
  r.cookie = header(req, "Cookie", g_cookie, sizeof g_cookie);
  r.x_e4m = header(req, "X-E4M", g_xe4m, sizeof g_xe4m);
  r.content_type = header(req, "Content-Type", g_ctype, sizeof g_ctype);
  r.iface = interface_of(req);
  r.peer = peer_of(req);
  const bool head = r.method == Method::Head;

  if (has_chunked(header(req, "Transfer-Encoding", g_te, sizeof g_te))) {
    return send_error(req, Err::Format, true);  // we never decode chunks
  }
  if (httpd_req_get_hdr_value_len(req, "Content-Length") > 0) {
    r.content_length =
        std::string_view(g_clen, format_u64(req->content_len, g_clen));
  }

  // The head alone decides first: nobody unauthorised makes this task wait
  // for a body (rest-api.md "Time limits").
  const size_t want = req->content_len;
  lock_api();
  const Admission admission = shared.api->admit(r, g_resp);
  unlock_api();
  if (admission.verdict == Admit::Refused) {
    return send_response(req, g_resp, head, want > 0);
  }
  if (admission.verdict == Admit::ReadBody) {
    // admit() refuses anything above the buffer.
    if (want > kBufBytes || !read_body(req, want, admission.body_budget_us)) {
      return ESP_FAIL;
    }
    r.body = std::string_view(reinterpret_cast<const char*>(g_buf), want);
  }

  lock_api();
  lock_settings();
  const Outcome out = shared.api->handle(r, g_resp);
  unlock_settings();
  unlock_api();
  // Logout and password changes end streams: let the SSE task re-check.
  if (r.method != Method::Get && r.method != Method::Head) {
    sse_mark(kBitSessions);
  }

  const bool unread = want > r.body.size();
  switch (out.action) {
    case Action::Respond:
      return send_response(req, g_resp, head, unread);
    case Action::Asset:
      return serve_asset(req, out.asset, head, unread);
    case Action::EventStream:
      return serve_events(req, out);
    case Action::OtaUpload:
      return run_ota(req, out);
  }
  return send_error(req, Err::Internal, unread);
}

}  // namespace

void stream_fd_add(int fd) {
  for (auto& f : g_stream_fds) {
    int expected = -1;
    if (f.compare_exchange_strong(expected, fd)) return;
  }
}

void stream_fd_remove(int fd) {
  for (auto& f : g_stream_fds) {
    int expected = fd;
    f.compare_exchange_strong(expected, -1);
  }
}

bool http_start() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.server_port = 80;
  cfg.stack_size = rtos::kStackHttpd;
  cfg.task_priority = rtos::kPrioHttpd;
  cfg.max_open_sockets = 7;  // needs CONFIG_LWIP_MAX_SOCKETS >= 12
  cfg.max_uri_handlers = 8;
  cfg.max_resp_headers = 12;
  cfg.lru_purge_enable = true;
  cfg.recv_wait_timeout = kRecvTimeoutS;
  cfg.send_wait_timeout = kSendTimeoutS;
  cfg.open_fn = &on_session_open;
  cfg.uri_match_fn = httpd_uri_match_wildcard;
  for (auto& f : g_stream_fds) f.store(-1);
  if (httpd_start(&shared.server, &cfg) != ESP_OK) {
    ESP_LOGE(kTag, "httpd_start failed");
    return false;
  }
  const esp_timer_create_args_t wd = {&watchdog_tick, nullptr,
                                      ESP_TIMER_TASK, "http_wd", false};
  if (esp_timer_create(&wd, &g_watchdog) != ESP_OK ||
      esp_timer_start_periodic(g_watchdog, kWatchdogPeriodUs) != ESP_OK) {
    ESP_LOGE(kTag, "request watchdog not started");
    return false;
  }
  static const httpd_method_t kMethods[] = {HTTP_GET, HTTP_HEAD, HTTP_POST,
                                            HTTP_PUT, HTTP_DELETE};
  for (httpd_method_t m : kMethods) {
    httpd_uri_t u = {};
    u.uri = "/*";
    u.method = m;
    u.handler = &on_request;
    if (httpd_register_uri_handler(shared.server, &u) != ESP_OK) {
      ESP_LOGE(kTag, "cannot register handler for method %d",
               static_cast<int>(m));
      return false;
    }
  }
  return true;
}

}  // namespace e4m::api::detail
