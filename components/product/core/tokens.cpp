#include "e4m/tokens.hpp"

#include <array>
#include <cstddef>
#include <string_view>

#include "e4m/token_table.hpp"

namespace e4m {
namespace {

constexpr std::array<std::string_view, 2> kPower = {"off", "on"};
constexpr std::array<std::string_view, 5> kMode = {"auto", "cool", "dry",
                                                   "fan", "heat"};
constexpr std::array<std::string_view, 6> kFan = {"auto", "quiet", "1",
                                                  "2",    "3",     "4"};
constexpr std::array<std::string_view, 7> kVane = {
    "auto", "1", "2", "3", "4", "5", "swing"};
constexpr std::array<std::string_view, 7> kWideVane = {
    "ll", "l", "c", "r", "rr", "split", "swing"};
constexpr std::array<std::string_view, 3> kOutdoorSource = {"none", "mqtt",
                                                            "rest"};
constexpr std::array<std::string_view, 7> kRhGate = {
    "unknown", "active", "no_source", "no_value", "warm", "summer", "no_clock"};
constexpr std::array<std::string_view, 8> kCmdReason = {
    "",     "range",   "unsupported", "invalid",
    "link", "timeout", "mismatch",    "busy"};

}  // namespace

std::string_view to_token(Power v) { return token_of(kPower, v); }
std::string_view to_token(Mode v) { return token_of(kMode, v); }
std::string_view to_token(Fan v) { return token_of(kFan, v); }
std::string_view to_token(Vane v) { return token_of(kVane, v); }
std::string_view to_token(WideVane v) { return token_of(kWideVane, v); }
std::string_view to_token(OutdoorSource v) {
  return token_of(kOutdoorSource, v);
}
std::string_view to_token(RhGate v) { return token_of(kRhGate, v); }
std::string_view to_token(CmdReason v) { return token_of(kCmdReason, v); }

std::optional<Power> parse_power(std::string_view s) {
  return parse_token<Power>(kPower, s);
}
std::optional<Mode> parse_mode(std::string_view s) {
  return parse_token<Mode>(kMode, s);
}
std::optional<Fan> parse_fan(std::string_view s) {
  return parse_token<Fan>(kFan, s);
}
std::optional<Vane> parse_vane(std::string_view s) {
  return parse_token<Vane>(kVane, s);
}
std::optional<WideVane> parse_wide_vane(std::string_view s) {
  return parse_token<WideVane>(kWideVane, s);
}

std::optional<OutdoorSource> parse_outdoor_source(std::string_view s) {
  return parse_token<OutdoorSource>(kOutdoorSource, s);
}

}  // namespace e4m
