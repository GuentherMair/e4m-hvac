#pragma once

#include <optional>
#include <string_view>

#include "e4m/product_events.hpp"

// Text tokens shared by MQTT and REST (docs/spec/mqtt.md "Tokens").
// Output is always lower case; parsing is case-insensitive. Pure.
namespace e4m {

std::string_view to_token(Power v);
std::string_view to_token(Mode v);
std::string_view to_token(Fan v);
std::string_view to_token(Vane v);
std::string_view to_token(WideVane v);
std::string_view to_token(OutdoorSource v);
std::string_view to_token(RhGate v);
// Empty for None.
std::string_view to_token(CmdReason v);

std::optional<Power> parse_power(std::string_view s);
std::optional<Mode> parse_mode(std::string_view s);
std::optional<Fan> parse_fan(std::string_view s);
std::optional<Vane> parse_vane(std::string_view s);
std::optional<WideVane> parse_wide_vane(std::string_view s);
std::optional<OutdoorSource> parse_outdoor_source(std::string_view s);

}  // namespace e4m
