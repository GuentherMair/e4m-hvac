#include "e4m/bus.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "e4m/mqtt_bridge/glue_config.hpp"
#include "e4m/mqtt_bridge/start.hpp"
#include "e4m/product_events.hpp"
#include "esp_log.h"

namespace e4m::mqtt_bridge {
namespace {

const char* const kTag = "mqtt_br";
constexpr uint32_t kPostWaitMs = 20;

enum Kind : uint8_t {
  kLink, kSettings, kStatus, kResult, kPacket, kPresent, kReading
};

BuildFlags build_flags() {
  BuildFlags f;
#if defined(E4M_SENSOR_BME688)
  f.sensor_kind = SensorKind::Bme688;
#elif defined(E4M_SENSOR_ENV4)
  f.sensor_kind = SensorKind::Env4;
#endif
#ifdef E4M_BSEC2
  f.bsec2 = true;
#endif
  return f;
}

class MqttGlue final : public BridgeTask, public ICommandSink {
 public:
  // ICommandSink (bridge task)
  void submit_hvac(const HvacSetCmd& cmd) override {
    if (!bus::post(CmdEvent::HvacSet, cmd, kPostWaitMs)) {
      ESP_LOGW(kTag, "hvac set not delivered (bus full)");
    }
  }
  void submit_remote_temp(const RemoteTempCmd& cmd) override {
    if (!bus::post(CmdEvent::RemoteTemp, cmd, kPostWaitMs)) {
      ESP_LOGW(kTag, "remote temp not delivered (bus full)");
    }
  }
  void submit_outdoor_temp(const OutdoorTempCmd& cmd) override {
    if (!bus::post(CmdEvent::OutdoorTemp, cmd, kPostWaitMs)) {
      ESP_LOGW(kTag, "outdoor temperature not delivered (bus full)");
    }
  }

 private:
  BridgeCore& bridge() override { return bridge_; }
  ConfigStatus configure(const settings::Settings& s,
                         const DeviceFacts& facts) override {
    return bridge_.configure(builder_.build(s, facts, build_flags()));
  }
  bool subscribe() override {
    return bus::subscribe(bus::base_of<HvacEvent>(), &on_hvac, this) &&
           bus::subscribe(bus::base_of<SensorEvent>(), &on_sensor, this);
  }
  void on_item(uint8_t kind, const void* data) override {
    switch (kind) {
      case kLink:
        bridge_.on_hvac_link(item_as<HvacLink>(data).connected);
        break;
      case kSettings:
        bridge_.on_hvac_settings(item_as<HvacSettings>(data));
        break;
      case kStatus: bridge_.on_hvac_status(item_as<HvacStatus>(data)); break;
      case kResult: bridge_.on_hvac_result(item_as<HvacCmdResult>(data)); break;
      case kPacket: bridge_.on_hvac_packet(item_as<HvacPacket>(data)); break;
      case kPresent:
        bridge_.on_sensor_present(item_as<SensorPresent>(data));
        break;
      case kReading: bridge_.on_sensor_reading(item_as<EnvReading>(data)); break;
      default: break;
    }
  }

  // Bus handlers (app loop): queue and return.
  static void on_hvac(void* ctx, int32_t id, const void* data, size_t) {
    if (data == nullptr) return;
    auto* g = static_cast<MqttGlue*>(ctx);
    switch (static_cast<HvacEvent>(id)) {
      case HvacEvent::Link:
        g->post(kLink, bus::payload_as<HvacLink>(data));
        break;
      case HvacEvent::Settings:
        g->post(kSettings, bus::payload_as<HvacSettingsEvt>(data).settings);
        break;
      case HvacEvent::Status:
        g->post(kStatus, bus::payload_as<HvacStatusEvt>(data).status);
        break;
      case HvacEvent::CmdResult:
        g->post(kResult, bus::payload_as<HvacCmdResult>(data));
        break;
      case HvacEvent::Packet:  // the unit can emit hundreds per second
        if (g->trace_enabled()) {
          g->post(kPacket, bus::payload_as<HvacPacket>(data));
        }
        break;
    }
  }
  static void on_sensor(void* ctx, int32_t id, const void* data, size_t) {
    if (data == nullptr) return;
    auto* g = static_cast<MqttGlue*>(ctx);
    if (id == static_cast<int32_t>(SensorEvent::Present)) {
      g->post(kPresent, bus::payload_as<SensorPresent>(data));
    } else if (id == static_cast<int32_t>(SensorEvent::Reading)) {
      g->post(kReading, bus::payload_as<SensorReading>(data).reading);
    }
  }

  ConfigBuilder builder_;
  Bridge bridge_{client(), *this, *this, *this};
};

MqttGlue& glue() {
  static MqttGlue instance;
  return instance;
}

}  // namespace

bool start(const mqtt_link::Deps& deps) { return glue().start(deps); }

void set_debug_flags(bool mqtt_log, bool packets) {
  glue().set_debug_flags(mqtt_log, packets);
}

bool debug_log_enabled() { return glue().debug_log_enabled(); }

void debug_log_line(std::string_view line) { glue().debug_log_line(line); }

}  // namespace e4m::mqtt_bridge
