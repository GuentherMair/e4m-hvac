#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/events.hpp"
#include "e4m/mqtt_bridge/config.hpp"
#include "e4m/mqtt_bridge/engine_discovery.hpp"
#include "e4m/mqtt_bridge/engine_throttle.hpp"
#include "e4m/mqtt_bridge/engine_topic.hpp"
#include "e4m/mqtt_bridge/ports.hpp"
#include "e4m/mqtt_bridge/product_entities.hpp"
#include "e4m/mqtt_bridge/product_topics.hpp"

namespace e4m::mqtt_bridge {

// Command ids of MQTT origin live above this value so they can never
// collide with ids issued by REST (which counts up from 1).
constexpr uint32_t kMqttCmdIdBase = 0x80000000u;

constexpr uint64_t kCoalesceUs = 30ull * 1000000ull;   // room_temp/compressor
constexpr uint64_t kHeartbeatUs = 60ull * 1000000ull;  // hvac/state, sys/state
constexpr uint64_t kEnvMinGapUs = 5ull * 1000000ull;
constexpr uint64_t kRetryGapUs = 500ull * 1000;        // after a failed publish
constexpr uint64_t kOversizeNoticeGapUs = 10ull * 1000000ull;

enum class ConfigStatus : uint8_t {
  Ok,
  BadBaseTopic,        // fatal: the bridge stays inert
  BadHostname,         // fatal
  BadNodeId,           // fatal
  BadDiscoveryPrefix,  // not fatal: discovery is forced off
  BadOutdoorTopic,     // not fatal: no outdoor input
  BadOutdoorPath,      // not fatal: no outdoor input
};

struct Stats {
  uint32_t retained_ignored = 0;   // retained messages seen (never acted on)
  uint32_t oversize_dropped = 0;   // payload > kMaxCommandBytes
  uint32_t unknown_topic = 0;
  uint32_t hvac_set_accepted = 0;
  uint32_t hvac_set_rejected = 0;
  uint32_t remote_temp_accepted = 0;
  uint32_t remote_temp_rejected = 0;
  uint32_t sys_set_accepted = 0;
  uint32_t sys_set_rejected = 0;
  uint32_t outdoor_accepted = 0;
  uint32_t outdoor_rejected = 0;
  uint32_t publish_failures = 0;
  uint32_t results_dropped = 0;
  uint32_t build_failures = 0;     // a document did not fit its buffer
};

struct Lwt {
  std::string_view topic;
  std::string_view payload;
  uint8_t qos = 1;
  bool retain = true;
};

// Pure MQTT core. Handlers only record; tick() publishes, so the glue calls
// tick(now) after every handler and again at next_due_us().
class Bridge {
 public:
  Bridge(ITransport& tx, ICommandSink& sink, ISysInfo& sys);

  // Commits only a valid config; an invalid one keeps the previous state.
  ConfigStatus configure(const MqttConfig& cfg);
  bool valid() const { return valid_; }
  // True after a config change that moves the base topic (LWT, subscriptions
  // follow it): the glue must reconnect. Cleared by on_link(false).
  bool reconnect_required() const { return reconnect_required_; }
  const Topics& topics() const { return topics_; }
  Lwt lwt() const;
  const Stats& stats() const { return stats_; }
  // Oversize command payloads dropped since the last non-zero return, at
  // most once per kOversizeNoticeGapUs (0 = nothing to say yet). The glue
  // logs the number from its own task; the payload is never kept.
  uint32_t take_oversize_notice(uint64_t now_us);

  // A planned restart is scheduled: publish the retained `offline` (QoS 1)
  // at once and nothing else from now on, not even after a reconnect. The
  // glue gives the transport time to flush before the restart fires.
  void on_rebooting();
  // The announced restart will not happen (a failed factory reset): announce
  // `online` again and run the connect sequence as after a reconnect.
  void on_reboot_cancelled();
  bool rebooting() const { return rebooting_; }

  // Transport lifecycle.
  void on_link(bool connected);
  void tick(uint64_t now_us);
  // Absolute time of the next useful tick; 0 = now, UINT64_MAX = idle.
  uint64_t next_due_us() const;

  // Incoming MQTT message. Retained messages are never acted on.
  void on_message(std::string_view topic, std::string_view payload,
                  bool retained);

  // Facts from the rest of the firmware.
  void on_hvac_link(bool connected);
  void on_hvac_settings(const HvacSettings& s);
  void on_hvac_status(const HvacStatus& s);
  void on_hvac_result(const HvacCmdResult& r);
  void on_sensor_present(const SensorPresent& p);
  void on_sensor_reading(const EnvReading& r);
  void on_net_up(uint32_t ip4, int8_t rssi);
  void on_net_down();
  void on_rssi(int8_t rssi);
  void on_time_synced(int64_t epoch_s, uint64_t at_us);

  // Debug streams; both drop silently unless their switch is on.
  void on_debug_log(std::string_view line);
  void on_hvac_packet(const HvacPacket& p);
  // Mirror switches changed elsewhere (REST); sys/set updates them itself.
  void set_debug_flags(bool mqtt_log, bool packets);
  bool debug_mqtt_log() const { return dbg_log_; }
  bool debug_packets() const { return dbg_packets_; }

 private:
  enum class Phase : uint8_t { Idle, Online, Subscribe, Discovery, Running };
  enum class EnvAvail : uint8_t { Unknown, Online, Offline };
  enum class ErrCode : uint8_t {
    None, Json, Invalid, Range, Unsupported, Link, Timeout, Mismatch, Busy
  };
  struct PendingResult {
    uint32_t id = 0;
    ErrCode err = ErrCode::None;
  };
  static constexpr size_t kResultCap = 8;
  static constexpr size_t kPendingIdCap = 16;
  // The fourth (outdoor temperature) only while a topic is configured.
  static constexpr size_t kSubCount = 4;

  // Publishing helpers; false = transport refused (retry later).
  bool send(const Topic& topic, std::string_view payload, uint8_t qos,
            bool retain, uint64_t now);
  bool send_hvac_state(uint64_t now);
  bool send_env(uint64_t now);
  bool send_env_availability(uint64_t now);
  bool hvac_state_due(uint64_t now) const;
  bool send_sys_state(uint64_t now);
  bool send_results(uint64_t now);
  DiscoverySequencer::Step run_discovery(uint64_t now);

  // Inbound.
  void handle_hvac_set(std::string_view payload);
  void handle_remote_temp(std::string_view payload);
  void handle_sys_set(std::string_view payload);
  void handle_outdoor(std::string_view payload);
  void configure_outdoor(const MqttConfig& cfg, ConfigStatus& status);
  uint32_t next_cmd_id();
  void remember_id(uint32_t id);
  bool forget_id(uint32_t id);
  void queue_result(uint32_t id, ErrCode err);
  void log_line(std::string_view line);

  bool env_significant() const;
  uint64_t env_due_us() const;
  bool env_wanted(uint64_t now) const;
  EnvAvail env_avail_wanted() const;
  void reset_transient();
  void note_failure(uint64_t now);
  DiscoveryContext discovery_context() const;
  void restart_discovery();
  void begin_running();
  bool results_pending() const { return result_count_ > 0; }

  ITransport& tx_;
  ICommandSink& sink_;
  ISysInfo& sys_;

  // Configuration (copied).
  bool valid_ = false;
  bool reconnect_required_ = false;
  bool rebooting_ = false;
  bool offline_sent_ = false;
  Topics topics_;
  FixedText<kMaxHostname> hostname_;
  FixedText<6> node_;
  FixedText<16> device_id_;
  FixedText<32> fw_;
  FixedText<kMaxDiscoveryPrefix> prefix_;
  EntityFeatures features_;
  uint16_t env_interval_s_ = 30;
  std::optional<float> altitude_m_;
  FixedText<kMaxOutdoorTopic> out_topic_;
  FixedText<kMaxOutdoorPath> out_path_;
  bool out_fahrenheit_ = false;

  // Link.
  bool connected_ = false;
  Phase phase_ = Phase::Idle;
  size_t sub_index_ = 0;
  DiscoverySequencer disc_;
  uint64_t fail_until_ = 0;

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

  // Commands and results.
  uint32_t cmd_counter_ = 0;
  std::array<uint32_t, kPendingIdCap> pending_ids_{};
  size_t pending_id_count_ = 0;
  std::array<PendingResult, kResultCap> results_{};
  size_t result_head_ = 0;
  size_t result_count_ = 0;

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

  // System.
  std::optional<uint32_t> ip4_;
  std::optional<int> rssi_;
  bool sys_dirty_ = false;
  Throttle sys_pub_{kHeartbeatUs};

  bool dbg_log_ = false;
  bool dbg_packets_ = false;

  Stats stats_;
  uint32_t oversize_noticed_ = 0;
  Throttle oversize_notice_{kOversizeNoticeGapUs};
  std::array<char, kMaxDiscoveryPayload + 1> scratch_{};
};

}  // namespace e4m::mqtt_bridge
