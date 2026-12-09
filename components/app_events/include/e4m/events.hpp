#pragma once

#include <cstdint>
#include <type_traits>

#include "e4m/types.hpp"

// Event catalogue (see docs/spec/events.md). Pure ids + POD payloads; the
// IDF glue maps each enum to an esp_event base. Owned centrally.
namespace e4m {

constexpr unsigned kMaxEventPayload = 96;

enum class SysEvent : int32_t {
  BootDone, RebootReq, FactoryResetReq, ConfigChanged, OtaStateChanged,
  SetupMode, TimeSynced, Rebooting, FactoryResetFailed
};
enum class NetEvent : int32_t { StaUp, StaDown, ApUp, ApDown, Rssi };
enum class HvacEvent : int32_t { Link, Settings, Status, CmdResult, Packet };
enum class CmdEvent : int32_t { HvacSet, RemoteTemp, OutdoorTemp };
enum class SensorEvent : int32_t { Present, Reading };
enum class MqttEvent : int32_t { Link };
enum class UiEvent : int32_t { BtnSetup, BtnReset };

struct RebootReq { RebootReason reason; };
struct ConfigChanged { ConfigGroup group; };
struct OtaStateChanged { OtaState state; uint8_t percent; };
struct SetupMode { bool active; uint64_t expires_at_us; };
struct TimeSynced { int64_t epoch_s; };
// Posted by the system glue when a planned reboot is scheduled (REST, OTA,
// MQTT, button): consumers flush state (BSEC save, MQTT offline).
struct Rebooting { RebootReason reason; uint32_t delay_ms; };

struct StaUp { uint32_t ip4; int8_t rssi; };  // ip4 in network byte order
struct StaDown { NetDownReason reason; };
struct NetRssi { int8_t rssi; };

struct HvacLink { bool connected; };
struct HvacSettingsEvt { HvacSettings settings; };
struct HvacStatusEvt { HvacStatus status; };
struct HvacCmdResult {
  uint32_t cmd_id;
  CmdResult result;
  CmdReason reason;
};
struct HvacPacket {
  PacketDir dir;
  uint8_t len;  // <= 32
  uint8_t data[32];
  uint64_t t_us;
};

struct HvacSetCmd {
  uint32_t cmd_id;
  CmdOrigin origin;
  SettingsPatch patch;
};
struct RemoteTempCmd {
  CmdOrigin origin;
  bool clear;       // true: revert to the unit's own sensor
  float value_c;    // ignored when clear
};

// One outdoor temperature from the MQTT bridge or the REST poller. The
// sensors owner uses it only while `source` is the configured one.
struct OutdoorTempCmd {
  OutdoorSource source;
  float value_c;
};

struct SensorPresent { bool present; SensorKind kind; };
struct SensorReading { EnvReading reading; };

struct MqttLink { bool connected; };

template <class T>
inline constexpr bool is_event_payload_v =
    std::is_trivially_copyable_v<T> && sizeof(T) <= kMaxEventPayload;

static_assert(is_event_payload_v<RebootReq>);
static_assert(is_event_payload_v<ConfigChanged>);
static_assert(is_event_payload_v<OtaStateChanged>);
static_assert(is_event_payload_v<SetupMode>);
static_assert(is_event_payload_v<TimeSynced>);
static_assert(is_event_payload_v<Rebooting>);
static_assert(is_event_payload_v<StaUp>);
static_assert(is_event_payload_v<StaDown>);
static_assert(is_event_payload_v<NetRssi>);
static_assert(is_event_payload_v<HvacLink>);
static_assert(is_event_payload_v<HvacSettingsEvt>);
static_assert(is_event_payload_v<HvacStatusEvt>);
static_assert(is_event_payload_v<HvacCmdResult>);
static_assert(is_event_payload_v<HvacPacket>);
static_assert(is_event_payload_v<HvacSetCmd>);
static_assert(is_event_payload_v<RemoteTempCmd>);
static_assert(is_event_payload_v<OutdoorTempCmd>);
static_assert(is_event_payload_v<SensorPresent>);
static_assert(is_event_payload_v<SensorReading>);
static_assert(is_event_payload_v<MqttLink>);

}  // namespace e4m
