#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/events.hpp"
#include "e4m/json/json.hpp"
#include "e4m/types.hpp"

// Product part: JSON documents we publish. Each writer returns false when
// the document did not fit or could not be completed; NaN is never printed.
namespace e4m::mqtt_bridge {

constexpr size_t kMaxStatePayload = 512;
constexpr uint8_t kEnvSchema = 1;

constexpr std::string_view kOnline = "online";
constexpr std::string_view kOffline = "offline";

struct HvacStateView {
  bool link = false;
  const HvacSettings* settings = nullptr;  // null until the unit reported
  const HvacStatus* status = nullptr;
};
bool write_hvac_state(json::Writer& w, const HvacStateView& v);

struct EnvDocInput {
  const EnvReading* reading = nullptr;
  uint32_t seq = 0;
  std::optional<int64_t> ts;           // UTC epoch s of the measurement
  std::optional<float> altitude_m;     // set: publish pressure_sl
  bool has_iaq = false;                // the build reports IAQ: valid.iaq
};
bool write_env_state(json::Writer& w, const EnvDocInput& in);
// Sensor-loss document: every valid flag false, no measurements.
bool write_env_loss(json::Writer& w, uint32_t seq, bool has_iaq);

struct SysStateView {
  std::string_view fw;
  std::optional<uint32_t> ip4;  // network byte order, as in StaUp
  std::optional<int> rssi;
  uint64_t uptime_s = 0;
  uint32_t heap_free = 0;
  std::string_view reset;
};
bool write_sys_state(json::Writer& w, const SysStateView& v);

struct ResultView {
  uint32_t id = 0;
  bool ok = false;
  // json|invalid|range|unsupported|link|timeout|mismatch; empty when ok
  std::string_view error;
};
bool write_result(json::Writer& w, const ResultView& v);
std::string_view error_token(CmdReason r);

// {"dir":"tx","hex":"fc 5a ..","t":<ms>}
bool write_packet(json::Writer& w, const HvacPacket& p);

// Dotted quad of an address in network byte order. out gets <= 15 chars.
size_t format_ip4(uint32_t ip4, char (&out)[16]);

}  // namespace e4m::mqtt_bridge
