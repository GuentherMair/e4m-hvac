#include "e4m/bus.hpp"
#include "e4m/hvac/start.hpp"
#include "e4m/product_api/routes.hpp"
#include "e4m/product_api/snapshot.hpp"
#include "e4m/product_api/start.hpp"
#include "e4m/product_api/state.hpp"
#include "e4m/tokens.hpp"

namespace e4m::api {
namespace {

enum Bit : uint32_t { kHvac = 1u << 0, kEnv = 1u << 1 };

class ProductApi final : public IProductApi,
                         public IStateSource,
                         public ICommandSink {
 public:
  explicit ProductApi(settings::Settings& s) : ctx_{this, this, &s} {
#ifdef E4M_BSEC2
    state_.set_env_iaq(true);
#endif
    on_config();
  }

  // IProductApi
  RouteGroup routes() override { return product_routes(ctx_); }
  void write_state(json::Writer& w) override {
    write_product_state(w, state_.get());
  }
  void publish(SseHub& hub, uint32_t bits) override {
    const ProductState s = state_.get();
    if ((bits & kHvac) != 0) publish_hvac(hub, s.hvac);
    if ((bits & kEnv) != 0) publish_env(hub, s.env);
  }
  bool subscribe() override {
    return bus::subscribe(bus::base_of<HvacEvent>(), &on_hvac, this) &&
           bus::subscribe(bus::base_of<SensorEvent>(), &on_sensor, this);
  }
  void on_config() override {
    const settings::UnitSettings& u = ctx_.settings->unit();
    state_.set_limits(settings::limits_from(u), u.display_f);
  }

  ProductState product() const override { return state_.get(); }

  // ICommandSink
  uint32_t next_cmd_id() override { return api::next_cmd_id(); }
  Post post(const HvacSetCmd& cmd) override {
    return bus::post(CmdEvent::HvacSet, cmd, 0) ? Post::Ok : Post::Busy;
  }
  Post post(const RemoteTempCmd& cmd) override {
    return bus::post(CmdEvent::RemoteTemp, cmd, 0) ? Post::Ok : Post::Busy;
  }

 private:
  // Handlers run on the app loop: copy, wake the SSE task.
  static void on_hvac(void* self, int32_t id, const void* data, size_t) {
    if (data == nullptr) return;
    ProductSnapshot& s = static_cast<ProductApi*>(self)->state_;
    switch (static_cast<HvacEvent>(id)) {
      case HvacEvent::Link:
        s.set_hvac_link(bus::payload_as<HvacLink>(data).connected);
        mark_product(kHvac);
        break;
      case HvacEvent::Settings:
        s.set_hvac_settings(bus::payload_as<HvacSettingsEvt>(data).settings);
        mark_product(kHvac);
        // The latch is stored before the event is posted (hvac glue).
        if (s.set_extended(hvac::extended_temp())) mark_state();
        break;
      case HvacEvent::Status:
        s.set_hvac_status(bus::payload_as<HvacStatusEvt>(data).status);
        mark_product(kHvac);
        break;
      case HvacEvent::CmdResult: {
        const auto& r = bus::payload_as<HvacCmdResult>(data);
        cmd_done(r.cmd_id, r.result == CmdResult::Applied, to_token(r.reason));
        break;
      }
      case HvacEvent::Packet:
        break;
    }
  }
  static void on_sensor(void* self, int32_t id, const void* data, size_t) {
    if (data == nullptr) return;
    ProductSnapshot& s = static_cast<ProductApi*>(self)->state_;
    if (id == static_cast<int32_t>(SensorEvent::Present)) {
      s.set_sensor_present(bus::payload_as<SensorPresent>(data));
    } else if (id == static_cast<int32_t>(SensorEvent::Reading)) {
      s.set_env_reading(bus::payload_as<SensorReading>(data).reading);
    } else {
      return;
    }
    mark_product(kEnv);
  }

  ProductCtx ctx_;
  ProductSnapshot state_;
};

}  // namespace

IProductApi& product_api(settings::Settings& settings) {
  static ProductApi instance(settings);
  return instance;
}

}  // namespace e4m::api
