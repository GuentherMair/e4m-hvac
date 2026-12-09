#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/api/http.hpp"
#include "e4m/auth/session.hpp"
#include "e4m/ports.hpp"

// ENGINE: table driven router. One auth::authorize() call per matched
// request, before any handler; handlers never check access themselves.
namespace e4m::api {

enum class RouteKind : uint8_t {
  Handler,      // fn fills the Response
  Asset,        // reported to the glue as an AssetRequest
  EventStream,  // reported to the glue; it opens an SSE stream
  OtaUpload,    // reported to the glue; it streams the body (fn = precheck)
};

// None: body ignored (GET). Json: content type and a non-empty body are
// required. JsonOptional: content type required, body ignored. Stream: raw
// body, `application/octet-stream`, never buffered.
enum class BodyMode : uint8_t { None, Json, JsonOptional, Stream };

// Facts the router gathered before the handler runs.
struct Caller {
  bool session_valid = false;
  std::optional<auth::Token> token;  // the presented sid, when valid
  bool setup_active = false;
  Interface iface = Interface::Sta;
  uint64_t now_us = 0;
};

struct HandlerArgs {
  const Request& req;
  const Caller& caller;
  void* ctx;  // the RouteGroup's context
};
using HandlerFn = void (*)(const HandlerArgs&, Response&);
// A refusal known from the head (lockout). True: `Response` is written. No
// side effects, it runs before the body is read and again before the handler.
using GateFn = bool (*)(const HandlerArgs&, Response&);

struct Route {
  Method method;
  std::string_view pattern;  // exact, or a prefix ending in "/*"
  AuthClass auth;
  RouteKind kind;
  BodyMode body;
  HandlerFn fn;
  GateFn gate = nullptr;
};

// A platform or product registers its routes with its own context.
struct RouteGroup {
  const Route* routes = nullptr;
  size_t count = 0;
  void* ctx = nullptr;
};

struct AssetRequest {
  std::string_view path;
  bool spa_fallback = false;  // unknown GET: serve the SPA index
};

enum class Action : uint8_t { Respond, Asset, EventStream, OtaUpload };

struct Outcome {
  Action action = Action::Respond;
  AssetRequest asset;                       // Action::Asset
  std::optional<uint64_t> content_length;   // Action::OtaUpload
  // Action::EventStream: the session that opened it. The glue re-validates
  // it at every ping (SessionTable::validate) and closes the stream when it
  // died (logout, password change, 12 h limit).
  std::optional<auth::Token> session;
};

// What to do with a request body, decided before any byte of it is read.
enum class Admit : uint8_t {
  Refused,   // `resp` is the final reply
  ReadBody,  // read the declared body within body_budget_us, then handle()
  NoBody,    // call handle() without reading anything
};
struct Admission {
  Admit verdict = Admit::Refused;
  uint64_t body_budget_us = 0;
};

class ISetupState {
 public:
  virtual ~ISetupState() = default;
  virtual bool setup_active() const = 0;
};

// The owner's switch for routes of class AuthClass::Read.
class IOpenRead {
 public:
  virtual ~IOpenRead() = default;
  virtual bool open_read() const = 0;
};

// The glue must send `resp` for Action::Respond; for the other actions the
// request is authorised and `resp` is untouched (status 0).
class Router {
 public:
  static constexpr size_t kMaxGroups = 4;
  // Location of the captive redirect (setup AP address).
  static constexpr std::string_view kCaptiveLocation = "http://192.168.4.1/";

  Router(const IClock& clock, auth::SessionTable& sessions,
         const ISetupState& setup)
      : clock_(clock), sessions_(sessions), setup_(setup) {}

  // False when full or the group is empty.
  bool add_group(const RouteGroup& group);

  // Without one, Read routes need a session like any other.
  void set_open_read(const IOpenRead* open) { open_read_ = open; }

  // `head` is the request without its body. Access, header and gate checks
  // happen here; handle() repeats them once the body is in.
  Admission admit(const Request& head, Response& resp) const;

  Outcome handle(const Request& req, Response& resp) const;

 private:
  struct Match {
    const Route* route = nullptr;
    void* ctx = nullptr;
    uint8_t methods = 0;  // bit mask of methods whose pattern matched
  };
  Match find(const Request& req) const;
  Outcome unknown(const Request& req, Response& resp, bool clean) const;
  // Everything the head decides; false: `resp` holds the refusal.
  bool check_head(const Route& route, void* ctx, const Request& req,
                  Caller& caller, std::optional<uint64_t>& length,
                  Response& resp) const;
  bool check_body(const Route& route, const Request& req, Response& resp,
                  const std::optional<uint64_t>& length) const;

  const IClock& clock_;
  auth::SessionTable& sessions_;
  const ISetupState& setup_;
  const IOpenRead* open_read_ = nullptr;
  std::array<RouteGroup, kMaxGroups> groups_{};
  size_t group_count_ = 0;
};

}  // namespace e4m::api
