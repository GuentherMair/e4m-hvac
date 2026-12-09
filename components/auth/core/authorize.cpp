#include "e4m/auth/authorize.hpp"

namespace e4m::auth {
namespace {

constexpr Decision deny(Verdict v) { return Decision{v}; }

}  // namespace

Decision authorize(const Request& r) {
  switch (r.route_class) {
    case AuthClass::None:
      break;
    case AuthClass::Session:
      if (!r.session_valid) return deny(Verdict::Unauthorized);
      break;
    case AuthClass::Read: {
      const bool safe = r.method == Method::Get || r.method == Method::Head;
      if (!r.session_valid &&
          !(r.open_read && safe && r.iface == Interface::Sta)) {
        return deny(Verdict::Unauthorized);
      }
      break;
    }
    case AuthClass::Setup:
      if (!(r.setup_mode_active && r.iface == Interface::Ap)) {
        return deny(Verdict::Forbidden);
      }
      break;
    default:
      return deny(Verdict::Forbidden);
  }
  const bool safe = r.method == Method::Get || r.method == Method::Head;
  if (!safe && !r.has_x_e4m_header) return deny(Verdict::CsrfRejected);
  return Decision{Verdict::Allow};
}

}  // namespace e4m::auth
