#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/settings/fixed_string.hpp"
#include "e4m/settings/result.hpp"

namespace e4m::settings {

constexpr size_t kHostnameMax = 32;
constexpr size_t kSsidMax = 32;
constexpr size_t kPskMin = 8;
constexpr size_t kPskMax = 63;
constexpr size_t kHostMax = 64;
constexpr size_t kCredentialMax = 64;
constexpr size_t kBaseTopicMax = 64;
constexpr size_t kPrefixMax = 32;
constexpr size_t kOutTopicMax = 64;
constexpr size_t kUrlMax = 192;
constexpr size_t kJsonPathMax = 32;
// One `{host}` is allowed, so the longest expansion is 64 - 6 + 32.
constexpr size_t kExpandedTopicMax = 96;

using Hostname = FixedString<kHostnameMax>;
using ExpandedTopic = FixedString<kExpandedTopicMax>;

// nullopt = valid. Checks run in the order Required, Length, Format.
using Check = std::optional<ErrorCode>;

// DNS label: [a-z0-9-], 1..32, no leading/trailing '-'.
Check check_hostname(std::string_view s);

// Topic levels of [A-Za-z0-9_.-] joined by single '/', optionally one
// literal `{host}` placeholder. 1..64.
Check check_base_topic(std::string_view s);

// Same level rules without the placeholder; 1..max.
Check check_topic_safe(std::string_view s, size_t max);

// [A-Za-z0-9._-], <= max. Empty is valid (caller decides what it means).
Check check_host(std::string_view s, size_t max);

// Free text <= max without control characters (UTF-8 allowed). Empty valid.
Check check_text(std::string_view s, size_t max);

// A concrete topic to subscribe to: no wildcards, control characters, `$`
// start or empty levels (spaces and UTF-8 are fine). Empty is valid.
Check check_subscribe_topic(std::string_view s, size_t max);

// `http://` or `https://` plus a host, printable ASCII only. Empty is valid.
Check check_http_url(std::string_view s, size_t max);

// A json::find_path path of <= max bytes. Empty is valid (a bare number).
Check check_json_path(std::string_view s, size_t max);

// Wi-Fi passphrase: empty (open network) or 8..63 printable ASCII.
Check check_psk(std::string_view s);

// Replaces each `{host}`; false if the result would not fit.
bool expand_base_topic(std::string_view tmpl, std::string_view hostname,
                       ExpandedTopic& out);

// "hvac-" + last three MAC bytes as lowercase hex.
Hostname default_hostname(const std::array<uint8_t, 6>& mac);

}  // namespace e4m::settings
