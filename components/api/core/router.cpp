#include "e4m/api/router.hpp"

#include "e4m/api/json_util.hpp"
#include "e4m/api/request_guard.hpp"
#include "e4m/net/captive.hpp"

namespace e4m::api {
namespace {

constexpr uint8_t kGet = 1, kPost = 2, kPut = 4, kDelete = 8;

uint8_t method_bit(Method m) {
  switch (m) {
    case Method::Get: return kGet;
    case Method::Post: return kPost;
    case Method::Put: return kPut;
    case Method::Delete: return kDelete;
    case Method::Head:
    case Method::Other: break;
  }
  return 0;
}

// Index = bit mask of GET(1) POST(2) PUT(4) DELETE(8).
constexpr std::string_view kAllow[16] = {
    "",
    "GET",
    "POST",
    "GET, POST",
    "PUT",
    "GET, PUT",
    "POST, PUT",
    "GET, POST, PUT",
    "DELETE",
    "GET, DELETE",
    "POST, DELETE",
    "GET, POST, DELETE",
    "PUT, DELETE",
    "GET, PUT, DELETE",
    "POST, PUT, DELETE",
    "GET, POST, PUT, DELETE"};

bool pattern_matches(std::string_view pattern, std::string_view path) {
  if (pattern.size() >= 2 && pattern.substr(pattern.size() - 2) == "/*") {
    const std::string_view prefix = pattern.substr(0, pattern.size() - 1);
    return path.size() > prefix.size() &&
           path.substr(0, prefix.size()) == prefix;
  }
  return pattern == path;
}

Err from_verdict(auth::Verdict v) {
  switch (v) {
    case auth::Verdict::Unauthorized: return Err::Auth;
    case auth::Verdict::CsrfRejected: return Err::Csrf;
    case auth::Verdict::Forbidden: return Err::Forbidden;
    case auth::Verdict::Allow: break;
  }
  return Err::Forbidden;  // unreachable for a denial: fail closed
}

bool takes_body(const Route& r) {
  return r.body == BodyMode::Json || r.body == BodyMode::JsonOptional;
}

// A body nobody has authenticated for gets the small cap.
uint64_t body_cap(const Route& r) {
  return takes_body(r) && r.auth != AuthClass::Session ? kPublicBodyMaxBytes
                                                       : kMaxBodyBytes;
}

}  // namespace

bool Router::add_group(const RouteGroup& group) {
  if (group.routes == nullptr || group.count == 0 ||
      group_count_ >= kMaxGroups) {
    return false;
  }
  groups_[group_count_++] = group;
  return true;
}

Router::Match Router::find(const Request& req) const {
  Match m;
  for (size_t g = 0; g < group_count_; ++g) {
    const RouteGroup& grp = groups_[g];
    for (size_t i = 0; i < grp.count; ++i) {
      const Route& r = grp.routes[i];
      if (!pattern_matches(r.pattern, req.path)) continue;
      m.methods = static_cast<uint8_t>(m.methods | method_bit(r.method));
      if (m.route == nullptr && r.method == req.method) {
        m.route = &r;
        m.ctx = grp.ctx;
      }
    }
  }
  return m;
}

Outcome Router::unknown(const Request& req, Response& resp, bool clean) const {
  Outcome out;
  if (is_api_path(req.path)) {
    respond_error(resp, Err::NotFound);
    return out;
  }
  const bool get = req.method == Method::Get;
  const bool probe_like = get || req.method == Method::Head ||
                          net::is_captive_probe_path(req.path);
  if (req.iface == Interface::Ap && probe_like) {
    resp.status = 302;
    resp.location = kCaptiveLocation;
    return out;
  }
  if (get && clean) {
    out.action = Action::Asset;
    out.asset = AssetRequest{req.path, true};
    return out;
  }
  respond_error(resp, Err::NotFound);
  return out;
}

bool Router::check_head(const Route& route, void* ctx, const Request& req,
                        Caller& caller, std::optional<uint64_t>& length,
                        Response& resp) const {
  caller.iface = req.iface;
  caller.now_us = clock_.now_us();
  caller.setup_active = setup_.setup_active();
  if (route.auth != AuthClass::Setup) {
    if (const auto token = auth::parse_sid(req.cookie)) {
      if (sessions_.validate(token->view(), caller.now_us)) {
        caller.session_valid = true;
        caller.token = *token;
      }
    }
  }

  auth::Request ar;
  ar.route_class = route.auth;
  ar.method = req.method;
  ar.has_x_e4m_header = header_is_one(req.x_e4m);
  ar.session_valid = caller.session_valid;
  ar.setup_mode_active = caller.setup_active;
  ar.iface = req.iface;
  ar.open_read = open_read_ != nullptr && open_read_->open_read();
  const auth::Decision decision = auth::authorize(ar);
  if (!decision.allowed()) {
    respond_error(resp, from_verdict(decision.verdict));
    return false;
  }

  const ParsedLength cl = parse_content_length(req.content_length);
  if (cl.state == Length::Valid) length = cl.value;

  if (route.body == BodyMode::Stream) {
    if (!is_octet_content_type(req.content_type)) {
      respond_error(resp, Err::Format);
      return false;
    }
  } else {
    if (length && *length > body_cap(route)) {
      respond_error(resp, Err::TooLarge);
      return false;
    }
    // A stream takes the socket over: nobody would read a body's remains.
    const bool left_over =
        route.kind == RouteKind::EventStream && length && *length != 0;
    if (cl.state == Length::Invalid || left_over) {
      respond_error(resp, Err::Format);
      return false;
    }
    if (takes_body(route) && !is_json_content_type(req.content_type)) {
      respond_error(resp, Err::Json);
      return false;
    }
  }

  const HandlerArgs args{req, caller, ctx};
  return route.gate == nullptr || !route.gate(args, resp);
}

bool Router::check_body(const Route& route, const Request& req, Response& resp,
                        const std::optional<uint64_t>& length) const {
  if (route.body == BodyMode::Stream) return true;
  if (req.body.size() > body_cap(route)) {
    respond_error(resp, Err::TooLarge);
    return false;
  }
  if (!takes_body(route)) return true;  // never read, so nothing to compare
  if (length && *length != req.body.size()) {
    respond_error(resp, Err::Format);
    return false;
  }
  if (route.body == BodyMode::Json && req.body.empty()) {
    respond_error(resp, Err::Json);
    return false;
  }
  return true;
}

Admission Router::admit(const Request& head, Response& resp) const {
  resp.reset();
  const Admission no_body{Admit::NoBody, 0};
  // No route, no body: handle() answers 404, 405, redirect or the SPA.
  if (!path_is_clean(head.path)) return no_body;
  const Match m = find(head);
  if (m.route == nullptr) return no_body;

  Caller caller;
  std::optional<uint64_t> length;
  if (!check_head(*m.route, m.ctx, head, caller, length, resp)) {
    return Admission{};
  }
  if (!takes_body(*m.route) || !length || *length == 0) return no_body;
  return Admission{Admit::ReadBody, m.route->auth == AuthClass::Session
                                        ? kBodyBudgetUs
                                        : kPublicBodyBudgetUs};
}

Outcome Router::handle(const Request& req, Response& resp) const {
  resp.reset();
  if (!path_is_clean(req.path)) return unknown(req, resp, false);

  const Match m = find(req);
  if (m.route == nullptr) {
    if (m.methods == 0) return unknown(req, resp, true);
    resp.allow = kAllow[m.methods];
    respond_error(resp, Err::Method);
    return Outcome{};
  }
  const Route& route = *m.route;

  Caller caller;
  Outcome out;
  if (!check_head(route, m.ctx, req, caller, out.content_length, resp) ||
      !check_body(route, req, resp, out.content_length)) {
    return Outcome{};
  }

  const HandlerArgs args{req, caller, m.ctx};
  switch (route.kind) {
    case RouteKind::Asset:
      out.action = Action::Asset;
      out.asset = AssetRequest{req.path, false};
      return out;
    case RouteKind::EventStream:
      out.action = Action::EventStream;
      out.session = caller.token;
      return out;
    case RouteKind::OtaUpload:
      if (route.fn != nullptr) route.fn(args, resp);
      if (resp.status != 0) return Outcome{};
      out.action = Action::OtaUpload;
      return out;
    case RouteKind::Handler:
      if (route.fn != nullptr) route.fn(args, resp);
      break;
  }
  // No handler may leave a request unanswered.
  if (resp.status == 0) respond_error(resp, Err::Internal);
  return Outcome{};
}

}  // namespace e4m::api
