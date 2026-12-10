#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/settings/device_context.hpp"
#include "e4m/settings/fixed_string.hpp"
#include "e4m/settings/result.hpp"
#include "e4m/settings/rules.hpp"
#include "e4m/types.hpp"

// PLATFORM group: Wi-Fi identity and time server.
namespace e4m::settings {

struct NetSettings {
  Hostname hostname;
  FixedString<kSsidMax> ssid;    // empty = not configured
  FixedString<kPskMax> psk;      // secret; empty = open network
  FixedString<kHostMax> ntp_server;  // empty disables SNTP
  // Local time for the web UI and the season: standard-time offset east of
  // UTC in minutes (-720..840, steps of 15) and a daylight-saving rule
  // (units::Dst: 0 none, 1 EU, 2 US/Canada, 3 Australia, 4 New Zealand).
  int16_t tz_offset_min = 0;
  uint8_t tz_dst = 0;
  // Anyone on the station side may read GET /api/state without a login.
  bool public_state = false;
  // The web UI shows the time with AM/PM instead of 0..23.
  bool clock_12h = false;

  friend bool operator==(const NetSettings& a, const NetSettings& b) {
    return a.hostname == b.hostname && a.ssid == b.ssid && a.psk == b.psk &&
           a.ntp_server == b.ntp_server &&
           a.tz_offset_min == b.tz_offset_min && a.tz_dst == b.tz_dst &&
           a.public_state == b.public_state && a.clock_12h == b.clock_12h;
  }
};

// Absent = keep. `psk` present = set (empty = open network);
// `clear_psk` deletes it. Views must outlive the call only.
struct NetPatch {
  std::optional<std::string_view> hostname;
  std::optional<std::string_view> ssid;
  std::optional<std::string_view> psk;
  bool clear_psk = false;
  std::optional<std::string_view> ntp_server;
  std::optional<int32_t> tz_offset_min;
  std::optional<int32_t> tz_dst;
  std::optional<bool> public_state;
  std::optional<bool> clock_12h;
};

// What may leave the device (REST, logs): secrets only as booleans.
struct NetPublic {
  Hostname hostname;
  FixedString<kSsidMax> ssid;
  bool psk_set = false;
  FixedString<kHostMax> ntp_server;
  int16_t tz_offset_min = 0;
  uint8_t tz_dst = 0;
  bool public_state = false;
  bool clock_12h = false;
};

NetPublic public_view(const NetSettings& v);

struct NetCodec {
  using Value = NetSettings;
  using Patch = NetPatch;
  using Public = NetPublic;
  static constexpr ConfigGroup kGroup = ConfigGroup::Net;
  static constexpr const char* kKey = "net";
  // 1: no time zone, 2: no public_state, 3: no clock_12h
  static constexpr uint8_t kVersion = 4;
  static constexpr size_t kMaxPayload = 200;

  static Value defaults(const DeviceContext& ctx);
  static void validate(const Value& current, const Patch& patch, Errors& errs);
  static Value apply(const Value& current, const Patch& patch);
  static size_t serialize(const Value& v, uint8_t* out, size_t cap);
  static bool deserialize(uint8_t version, const uint8_t* p, size_t n,
                          Value& out);
  static Public public_view(const Value& v) { return settings::public_view(v); }
};

}  // namespace e4m::settings
