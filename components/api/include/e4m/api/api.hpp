#pragma once

#include "e4m/api/ota_upload.hpp"
#include "e4m/api/platform_routes.hpp"
#include "e4m/api/product_routes.hpp"
#include "e4m/api/router.hpp"

// PRODUCT assembly: platform routes + product routes behind one router.
namespace e4m::api {

struct ApiDeps {
  const IClock& clock;
  auth::SessionTable& sessions;
  auth::LoginGuard& guard;
  auth::ICrypto& crypto;
  auth::IRandom& random;
  settings::Settings& settings;
  ISetupMode& setup;
  IWifiScan& wifi;
  ILogSource& logs;
  IDebugControl& debug;
  ISystemControl& system;
  IStateSource& state;
  ICommandSink& commands;
  OtaUpload* ota = nullptr;  // optional
  ILog* log = nullptr;       // optional
  BuildInfo build;
  IRequestLocks* locks = nullptr;  // optional
};

class Api {
 public:
  explicit Api(const ApiDeps& deps);
  Api(const Api&) = delete;
  Api& operator=(const Api&) = delete;

  // See Router::admit; a refused setup attempt is audited here.
  Admission admit(const Request& head, Response& resp) {
    const Admission a = router_.admit(head, resp);
    if (a.verdict == Admit::Refused) audit_setup(platform_, head, resp);
    return a;
  }
  // See Router::handle; also writes the setup audit line.
  Outcome handle(const Request& req, Response& resp) {
    const Outcome out = router_.handle(req, resp);
    audit_setup(platform_, req, resp);
    return out;
  }
  // The 3 s button hold. Call under the same lock as handle().
  void clear_lockouts() { lift_lockouts(platform_); }
  OtaUpload* ota() const { return platform_.ota; }

 private:
  // Reads the switch under the locks the glue holds for every request.
  class OpenRead final : public IOpenRead {
   public:
    explicit OpenRead(const settings::Settings& s) : settings_(s) {}
    bool open_read() const override { return settings_.net().public_state; }

   private:
    const settings::Settings& settings_;
  };

  PlatformCtx platform_;
  ProductCtx product_;
  OpenRead open_read_;
  Router router_;
};

}  // namespace e4m::api
