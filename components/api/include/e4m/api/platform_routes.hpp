#pragma once

#include <string_view>

#include "e4m/api/ota_upload.hpp"
#include "e4m/api/ports.hpp"
#include "e4m/api/router.hpp"
#include "e4m/api/throttle.hpp"
#include "e4m/auth/lockout.hpp"
#include "e4m/auth/ports.hpp"
#include "e4m/auth/session.hpp"
#include "e4m/net/scan.hpp"
#include "e4m/settings/settings.hpp"

// PLATFORM routes: assets, hello, login/logout, password, events, net and
// mqtt config, wifi scan, setup, log, debug, ota, reboot, factory reset.
namespace e4m::api {

struct BuildInfo {
  std::string_view fw;       // static text, e.g. "1.0.0"
  std::string_view lang;     // UI language of this image
  std::string_view project;  // expected OTA project name
};

struct PlatformCtx {
  const IClock* clock = nullptr;
  auth::SessionTable* sessions = nullptr;
  auth::LoginGuard* guard = nullptr;
  auth::ICrypto* crypto = nullptr;
  auth::IRandom* random = nullptr;
  settings::Settings* settings = nullptr;
  ISetupMode* setup = nullptr;
  IWifiScan* wifi = nullptr;
  ILogSource* logs = nullptr;
  IDebugControl* debug = nullptr;
  ISystemControl* system = nullptr;
  ILog* log = nullptr;      // optional
  IRequestLocks* locks = nullptr;  // optional: PBKDF2 runs without them
  OtaUpload* ota = nullptr;  // optional; the OTA route answers 503 without
  BuildInfo build;
  net::ScanLimiter scan_limiter;
  SetupLimiter setup_limiter;
  LineThrottle setup_refusals;  // log lines of refused setup attempts
  LineThrottle failure_lines;   // ... of failed password checks
  LineThrottle lock_lines;      // ... of those that locked
};

RouteGroup platform_routes(PlatformCtx& ctx);

// Physical presence: every login lockout and the setup rate limit.
void lift_lockouts(PlatformCtx& ctx);

// Call after every request: logs POST /api/setup attempts, also those the
// router refused, with the source address and outcome.
void audit_setup(PlatformCtx& ctx, const Request& req, const Response& resp);

}  // namespace e4m::api
