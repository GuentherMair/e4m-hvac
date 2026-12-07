#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/settings/result.hpp"

namespace e4m::settings {

// Stored form of one group: [version][payload...][crc32 LE over all before].
constexpr size_t kBlobOverhead = 1 + 4;

// blob[0..body_len) holds version + payload; appends the CRC. Returns the
// total length, or 0 if `cap` is too small.
size_t seal_blob(uint8_t* blob, size_t body_len, size_t cap);

struct BlobView {
  LoadStatus status = LoadStatus::Truncated;  // Ok, Truncated or BadCrc
  uint8_t version = 0;
  const uint8_t* payload = nullptr;
  size_t payload_len = 0;
};

BlobView open_blob(const uint8_t* blob, size_t len);

}  // namespace e4m::settings
