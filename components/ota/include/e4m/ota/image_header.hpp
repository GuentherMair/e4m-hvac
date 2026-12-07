#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace e4m::ota {

// ESP image layout (esp_image_header_t, segment header, esp_app_desc_t).
inline constexpr uint8_t kImageMagic = 0xE9;
inline constexpr size_t kMaxImageSegments = 16;
inline constexpr size_t kChipIdOffset = 12;  // u16 little endian
inline constexpr uint16_t kChipIdEsp32S3 = 0x0009;
// 24 byte image header + 8 byte first segment header.
inline constexpr size_t kAppDescOffset = 32;
inline constexpr uint32_t kAppDescMagic = 0xABCD5432;
inline constexpr size_t kProjectNameOffset = kAppDescOffset + 48;
inline constexpr size_t kProjectNameSize = 32;
// Bytes needed before every check can have an answer.
inline constexpr size_t kHeaderBytesNeeded =
    kProjectNameOffset + kProjectNameSize;

enum class HeaderResult : uint8_t {
  NeedMore,
  Ok,
  BadMagic,  // also: segment count outside 1..16
  WrongChip,
  BadDescriptor,
  WrongProject,
};

// Checks the stream prefix as it arrives, whatever the chunk boundaries.
// Each result appears as soon as the bytes it depends on are present, and
// stays sticky once decided. Holds the first kHeaderBytesNeeded bytes.
class ImageHeaderCheck {
 public:
  explicit ImageHeaderCheck(std::string_view expected_project);

  HeaderResult feed(const uint8_t* data, size_t len);
  HeaderResult result() const { return result_; }

  // Prefix bytes kept so far (at most kHeaderBytesNeeded).
  const uint8_t* bytes() const { return buf_.data(); }
  size_t held() const { return held_; }

 private:
  HeaderResult evaluate() const;

  std::array<uint8_t, kHeaderBytesNeeded> buf_{};
  size_t held_ = 0;
  std::array<char, kProjectNameSize> expected_{};
  size_t expected_len_ = 0;
  bool expected_fits_ = true;
  HeaderResult result_ = HeaderResult::NeedMore;
};

}  // namespace e4m::ota
