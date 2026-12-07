#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

#include "e4m/ota/image_header.hpp"

namespace otatest {

inline constexpr const char* kProject = "e4m-hvac";

// Byte offsets inside the synthetic image (esp_image_format).
inline constexpr size_t kOffMagic = 0;
inline constexpr size_t kOffSegments = 1;
inline constexpr size_t kOffChip = 12;
inline constexpr size_t kOffDescMagic = 32;
inline constexpr size_t kOffProject = 80;

inline void put_le32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
  for (size_t i = 0; i < 4; ++i) v[at + i] = uint8_t(x >> (8 * i));
}

// A valid ESP32-S3 app image of `size` bytes (>= 256): image header,
// first segment header, esp_app_desc_t, then a filler pattern.
inline std::vector<uint8_t> make_image(size_t size = 4096,
                                       std::string_view project = kProject) {
  std::vector<uint8_t> v(size, 0);
  v[0] = 0xE9;
  v[1] = 5;                    // segment count
  v[2] = 0x02;                 // spi mode DIO
  v[3] = 0x4F;                 // speed / size
  put_le32(v, 4, 0x40375000);  // entry
  v[8] = 0xEE;                 // wp pin disabled
  v[12] = 0x09;                // chip id ESP32-S3, little endian
  v[13] = 0x00;
  v[23] = 1;                   // hash appended
  put_le32(v, 24, 0x3C010020);  // segment 0 load addr
  put_le32(v, 28, uint32_t(size - 32));
  put_le32(v, 32, 0xABCD5432);  // esp_app_desc_t magic
  std::memcpy(&v[48], "1.0.0", 5);
  std::memcpy(&v[kOffProject], project.data(),
              project.size() < 32 ? project.size() : 32);
  for (size_t i = 256; i < size; ++i) v[i] = uint8_t(i * 7u + 3u);
  return v;
}

}  // namespace otatest
