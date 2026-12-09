#include "e4m/tokens.hpp"

#include <array>
#include <cstddef>
#include <string_view>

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

// Table index equals the enum value. Out of range yields an empty token.
template <typename E, std::size_t N>
std::string_view token_of(const std::array<std::string_view, N>& table,
                          E v) {
  const auto i = static_cast<std::size_t>(v);
  return i < N ? table[i] : std::string_view();
}

// Tokens are ASCII lower case; only A-Z is folded, so any non-ASCII
// or NUL byte can never equal a token character.
char fold(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

template <typename E, std::size_t N>
bool parse_index(const std::array<std::string_view, N>& table,
                 std::string_view s, E& out) {
  if (s.empty()) return false;
  for (std::size_t i = 0; i < N; ++i) {
    const std::string_view t = table[i];
    if (t.size() != s.size()) continue;
    bool equal = true;
    for (std::size_t k = 0; k < s.size() && equal; ++k) {
      equal = fold(s[k]) == t[k];
    }
    if (equal) {
      out = static_cast<E>(i);
      return true;
    }
  }
  return false;
}

template <typename E, std::size_t N>
std::optional<E> parse_with(const std::array<std::string_view, N>& table,
                            std::string_view s) {
  E v{};
  if (parse_index(table, s, v)) return v;
  return std::nullopt;
}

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

std::optional<Power> parse_power(std::string_view s) {
  return parse_with<Power>(kPower, s);
}
std::optional<Mode> parse_mode(std::string_view s) {
  return parse_with<Mode>(kMode, s);
}
std::optional<Fan> parse_fan(std::string_view s) {
  return parse_with<Fan>(kFan, s);
}
std::optional<Vane> parse_vane(std::string_view s) {
  return parse_with<Vane>(kVane, s);
}
std::optional<WideVane> parse_wide_vane(std::string_view s) {
  return parse_with<WideVane>(kWideVane, s);
}

std::optional<OutdoorSource> parse_outdoor_source(std::string_view s) {
  return parse_with<OutdoorSource>(kOutdoorSource, s);
}

}  // namespace e4m
