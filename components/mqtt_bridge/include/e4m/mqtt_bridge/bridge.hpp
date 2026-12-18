#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/mqtt_bridge/config.hpp"
#include "e4m/mqtt_bridge/ports.hpp"
#include "e4m/mqtt_bridge/product_entities.hpp"
#include "e4m/mqtt_bridge/product_topics.hpp"
#include "e4m/mqtt_link/bridge_core.hpp"
#include "e4m/mqtt_link/state_topic.hpp"
#include "e4m/product_events.hpp"

namespace e4m::mqtt_bridge {

constexpr uint64_t kCoalesceUs = 30ull * 1000000ull;  // room_temp/compressor
constexpr uint64_t kEnvMinGapUs = 5ull * 1000000ull;

struct Stats : CoreStats {
  uint32_t hvac_set_accepted = 0;
  uint32_t hvac_set_rejected = 0;
  uint32_t remote_temp_accepted = 0;
  uint32_t remote_temp_rejected = 0;
  uint32_t outdoor_accepted = 0;
  uint32_t outdoor_rejected = 0;
};

// The heat pump and the sensors on MQTT: hvac/*, env/*, and an outdoor
// temperature topic that it listens to.
class Bridge final : public BridgeCore {
 public:
  Bridge(ITransport& tx, ICommandSink& sink, ICoreSink& core, ISysInfo& sys)
      : BridgeCore(tx, core, sys, stats_), sink_(sink) {}

  // Commits only a valid config; an invalid one keeps the previous state.
  ConfigStatus configure(const MqttConfig& cfg);
  const Topics& topics() const { return topics_; }
  const Stats& stats() const { return stats_; }

  // Facts from the rest of the firmware.
  void on_hvac_link(bool connected);
  void on_hvac_settings(const HvacSettings& s);
  void on_hvac_status(const HvacStatus& s);
  void on_hvac_result(const HvacCmdResult& r);
  void on_sensor_present(const SensorPresent& p);
  void on_sensor_reading(const EnvReading& r);
  void on_time_synced(int64_t epoch_s, uint64_t at_us) override;
  // Drops silently unless debug.packets is on.
  void on_hvac_packet(const HvacPacket& p);

 private:
  enum class EnvAvail : uint8_t { Unknown, Online, Offline };

  const IEntityCatalog& catalog() const override { return catalog_; }
  size_t commands(Sub* out) const override;
  void on_command(size_t index, std::string_view payload) override;
  std::string_view result_topic() const override;
  size_t foreign(Sub* out) const override;
  void on_foreign(size_t index, std::string_view payload,
                  bool retained) override;
  bool send_product(uint64_t now) override;
  uint64_t product_due_us() const override;
  void reset_product() override;
  void begin_product() override;

  void configure_outdoor(const MqttConfig& cfg, std::string_view base,
                         ConfigStatus& status);
  void handle_hvac_set(std::string_view payload);
  void handle_remote_temp(std::string_view payload);
  bool hvac_state_due(uint64_t now) const;
  bool send_hvac_state(uint64_t now);
  bool send_env(uint64_t now);
  bool send_env_availability(uint64_t now);
  bool env_significant() const;
  uint64_t env_due_us() const;
  bool env_wanted(uint64_t now) const;
  EnvAvail env_avail_wanted() const;

  Stats stats_;
  ICommandSink& sink_;
  Topics topics_;
  EntityFeatures features_;
  ProductCatalog catalog_{features_};
  std::optional<float> altitude_m_;
  FixedText<kMaxOutdoorTopic> out_topic_;
  FixedText<kMaxOutdoorPath> out_path_;
  bool out_fahrenheit_ = false;

  // HVAC state.
  bool hvac_link_ = false;
  bool have_settings_ = false;
  bool have_status_ = false;
  HvacSettings settings_;
  HvacStatus status_;
  bool state_immediate_ = false;
  bool state_slow_ = false;
  Throttle coalesce_{kCoalesceUs};
  Throttle heartbeat_{kHeartbeatUs};

  // Environment.
  SensorKind observed_kind_ = SensorKind::None;  // from SENSOR_PRESENT
  bool sensor_known_ = false;
  bool sensor_present_ = false;
  bool have_reading_ = false;
  bool reading_new_ = false;
  EnvReading reading_;
  bool have_env_pub_ = false;
  EnvReading env_pub_;  // values of the last published document
  Throttle env_gap_{kEnvMinGapUs};
  Throttle env_interval_{30ull * 1000000ull};
  uint32_t env_seq_ = 0;
  bool loss_pending_ = false;
  EnvAvail env_avail_pub_ = EnvAvail::Unknown;
  std::optional<int64_t> epoch_anchor_s_;
  uint64_t epoch_anchor_us_ = 0;
};

}  // namespace e4m::mqtt_bridge
