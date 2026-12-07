#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace e4m::json::detail {

// Longest output of format_fixed: sign, 39 integer digits, point, 9 decimals.
constexpr size_t kFixedChars = 64;

// Fixed notation of a finite float rounded to `decimals` (<= 9) places, half
// away from zero on the exact binary value; always at least one decimal.
size_t format_fixed(float v, unsigned decimals, char* out);

// Append the decimal digits of v to out; returns the count.
size_t format_u64(uint64_t v, char* out);

// `text` must be a whole JSON number; anything else gives nullopt.
std::optional<int64_t> number_to_int64(std::string_view text);
std::optional<double> number_to_double(std::string_view text);

}  // namespace e4m::json::detail
