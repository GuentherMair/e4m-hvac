#pragma once

#include <array>
#include <string_view>

#include "e4m/product_policy.hpp"

// Identity of this firmware (e4x-modules docs/product-contract.md). Never
// change kNamePrefix, kNvsNamespace or kDeviceIdPrefix: deployed units would
// lose their settings or appear twice.
namespace e4m::product {

inline constexpr std::string_view kNamePrefix = "hvac";
inline constexpr const char* kNvsNamespace = "e4m";
// The BSEC2 calibration state.
inline constexpr std::array<const char*, 1> kExtraNvsNamespaces{"e4m_bsec"};
inline constexpr std::string_view kBaseTopic = "e4m/{host}";
inline constexpr std::string_view kDeviceIdPrefix = "e4m_";
inline constexpr std::string_view kManufacturer = "e4m-hvac";
inline constexpr std::string_view kModel = "Atom S3 Lite";

// The debug stream switch in REST: PUT /api/debug {"packets":true}.
inline constexpr const char* kTraceName = "packets";

inline constexpr int kButtonPin = 41;  // active low
inline constexpr int kLedPin = 35;     // WS2812

inline constexpr ApFallback kApFallback = ApFallback::WhenOffline;

}  // namespace e4m::product
