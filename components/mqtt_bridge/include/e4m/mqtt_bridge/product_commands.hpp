#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/mqtt_link/payloads.hpp"
#include "e4m/mqtt_link/rx_assembler.hpp"
#include "e4m/product_events.hpp"

// Product part: strict parsing of the three command topics. Pure.
namespace e4m::mqtt_bridge {

using namespace mqtt_link;

// Range, grid and `heat` support are checked by the hvac driver, which
// answers with range/unsupported; only types and tokens are checked here.
struct HvacSetParse {
  CmdParseError error = CmdParseError::None;
  SettingsPatch patch;  // empty unless error == None
};
HvacSetParse parse_hvac_set(std::string_view payload);

struct RemoteTempParse {
  CmdParseError error = CmdParseError::None;
  bool clear = false;
  float value_c = 0.0f;
};
// number | {"temp":n} | null | {"temp":null} | empty means clear.
// A number outside the accepted range gives Range, never a clamped value.
RemoteTempParse parse_remote_temp(std::string_view payload);

}  // namespace e4m::mqtt_bridge
