#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/product_events.hpp"
#include "e4m/json/json.hpp"
#include "e4m/mqtt_link/payloads.hpp"
#include "e4m/product_events.hpp"

// Product part: JSON documents we publish. Each writer returns false when
// the document did not fit or could not be completed; NaN is never printed.
namespace e4m::mqtt_bridge {

using namespace mqtt_link;

constexpr uint8_t kEnvSchema = 1;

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

std::string_view error_token(CmdReason r);

// {"dir":"tx","hex":"fc 5a ..","t":<ms>}
bool write_packet(json::Writer& w, const HvacPacket& p);

}  // namespace e4m::mqtt_bridge
