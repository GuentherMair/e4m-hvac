#include "e4m/settings/blob.hpp"

#include "e4m/settings/crc32.hpp"

namespace e4m::settings {

size_t seal_blob(uint8_t* blob, size_t body_len, size_t cap) {
  if (body_len < 1 || body_len + 4 > cap) return 0;
  const uint32_t c = crc32(blob, body_len);
  for (size_t i = 0; i < 4; ++i) {
    blob[body_len + i] = static_cast<uint8_t>(c >> (8 * i));
  }
  return body_len + 4;
}

BlobView open_blob(const uint8_t* blob, size_t len) {
  BlobView v;
  if (blob == nullptr || len < kBlobOverhead) return v;
  const size_t body = len - 4;
  uint32_t stored = 0;
  for (size_t i = 0; i < 4; ++i) {
    stored |= static_cast<uint32_t>(blob[body + i]) << (8 * i);
  }
  if (stored != crc32(blob, body)) {
    v.status = LoadStatus::BadCrc;
    return v;
  }
  v.status = LoadStatus::Ok;
  v.version = blob[0];
  v.payload = blob + 1;
  v.payload_len = body - 1;
  return v;
}

}  // namespace e4m::settings
