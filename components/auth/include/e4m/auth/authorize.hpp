#pragma once

#include <cstdint>
#include <string_view>

namespace e4m::auth {

enum class AuthClass : uint8_t { None, Session, Setup, Read };
enum class Method : uint8_t { Get, Head, Post, Put, Delete, Other };
enum class Interface : uint8_t { Sta, Ap };

// Facts about one request, gathered by the router before any handler runs.
// Defaults are the most restrictive reading.
struct Request {
  AuthClass route_class = AuthClass::Session;
  Method method = Method::Other;
  bool has_x_e4m_header = false;  // `X-E4M: 1` present
  bool session_valid = false;     // valid `sid` cookie
  bool setup_mode_active = false;
  Interface iface = Interface::Sta;
  bool open_read = false;         // the owner allows reads without a login
};

// Allow is not the zero value: a default Decision denies (fail closed).
enum class Verdict : uint8_t { Unauthorized, CsrfRejected, Forbidden, Allow };

struct Decision {
  Verdict verdict = Verdict::Unauthorized;

  constexpr bool allowed() const { return verdict == Verdict::Allow; }
  // HTTP status of the denial; 0 when allowed.
  constexpr uint16_t status() const {
    switch (verdict) {
      case Verdict::Unauthorized: return 401;
      case Verdict::CsrfRejected:
      case Verdict::Forbidden: return 403;
      case Verdict::Allow: break;
    }
    return 0;
  }
  // Stable `error` code of the REST error body; empty when allowed.
  constexpr std::string_view code() const {
    switch (verdict) {
      case Verdict::Unauthorized: return "auth";
      case Verdict::CsrfRejected: return "csrf";
      case Verdict::Forbidden: return "forbidden";
      case Verdict::Allow: break;
    }
    return {};
  }
};

// The ONE access decision for every route (handlers never check auth).
// 1. Route gate: Session needs a valid session (else 401 auth); Setup needs
//    setup mode active AND the SoftAP interface (else 403 forbidden), a
//    session does not substitute; None is open. Read is a Session route that
//    GET/HEAD may also reach without one when `open_read` is set and the
//    request came in on the station side. Unknown class: 403.
// 2. CSRF: every method other than GET/HEAD needs X-E4M, for all classes
//    including `None` (login) and Setup; else 403 csrf.
// The gate runs first, so anonymous clients learn nothing about headers.
Decision authorize(const Request& request);

}  // namespace e4m::auth
