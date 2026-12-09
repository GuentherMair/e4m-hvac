#pragma once

#include <cstdint>
#include <string_view>

#include "e4m/api/platform_state.hpp"
#include "e4m/events.hpp"
#include "e4m/types.hpp"
#include "e4m/units/local_time.hpp"

// PRODUCT (HVAC firmware): state snapshot and command ports.
namespace e4m::api {

struct HvacSnapshot {
  bool link = false;
  bool stale = false;          // values are the last known ones
  bool have_settings = false;  // power..wide_vane were ever reported
  bool have_status = false;    // operating / compressor were ever reported
  HvacSettings settings;
  HvacStatus status;  // room_temp NaN = unknown; remote_active always valid
};

struct EnvSnapshot {
  bool present = false;
  SensorKind kind = SensorKind::None;
  bool has_iaq = false;  // the build reports IAQ (BSEC2): `valid.iaq` exists
  bool have_reading = false;
  EnvReading reading;  // NaN / 0xFF fields are omitted from the JSON
};

struct StateSnapshot {
  HvacSnapshot hvac;
  Limits limits;
  bool display_f = false;  // unit.display_f, reported inside `limits`
  EnvSnapshot env;
  NetSnapshot net;
  SysSnapshot sys;
  units::TzRule tz;  // net.tz_*: turns the clock into local time
};

class IStateSource {
 public:
  virtual ~IStateSource() = default;
  virtual StateSnapshot snapshot() const = 0;
};

enum class Post : uint8_t { Ok, Busy, NotReady };

// Emits CMD_* events. The sink owns the monotonically increasing cmd_id so
// REST and MQTT never collide.
class ICommandSink {
 public:
  virtual ~ICommandSink() = default;
  virtual uint32_t next_cmd_id() = 0;
  virtual Post post(const HvacSetCmd& cmd) = 0;
  virtual Post post(const RemoteTempCmd& cmd) = 0;
};

}  // namespace e4m::api
