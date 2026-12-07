#include "e4m/ota/image_header.hpp"

#include <algorithm>
#include <cstring>

namespace e4m::ota {

namespace {

uint32_t le32(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
         uint32_t(p[3]) << 24;
}

}  // namespace

ImageHeaderCheck::ImageHeaderCheck(std::string_view expected_project) {
  if (expected_project.size() > kProjectNameSize) {
    expected_fits_ = false;
    return;
  }
  expected_len_ = expected_project.size();
  std::copy(expected_project.begin(), expected_project.end(),
            expected_.begin());
}

HeaderResult ImageHeaderCheck::feed(const uint8_t* data, size_t len) {
  if (result_ != HeaderResult::NeedMore || len == 0) return result_;
  const size_t take = std::min(len, kHeaderBytesNeeded - held_);
  std::memcpy(buf_.data() + held_, data, take);
  held_ += take;
  result_ = evaluate();
  return result_;
}

// A check runs once all bytes it reads are present, earliest field first.
HeaderResult ImageHeaderCheck::evaluate() const {
  if (held_ < 1) return HeaderResult::NeedMore;
  if (buf_[0] != kImageMagic) return HeaderResult::BadMagic;

  if (held_ < 2) return HeaderResult::NeedMore;
  if (buf_[1] == 0 || buf_[1] > kMaxImageSegments) {
    return HeaderResult::BadMagic;
  }

  if (held_ < kChipIdOffset + 2) return HeaderResult::NeedMore;
  const uint16_t chip =
      uint16_t(buf_[kChipIdOffset] | buf_[kChipIdOffset + 1] << 8);
  if (chip != kChipIdEsp32S3) return HeaderResult::WrongChip;

  if (held_ < kAppDescOffset + 4) return HeaderResult::NeedMore;
  if (le32(&buf_[kAppDescOffset]) != kAppDescMagic) {
    return HeaderResult::BadDescriptor;
  }

  if (held_ < kHeaderBytesNeeded) return HeaderResult::NeedMore;
  const uint8_t* name = &buf_[kProjectNameOffset];
  size_t name_len = 0;
  while (name_len < kProjectNameSize && name[name_len] != 0) ++name_len;
  const bool same = expected_fits_ && name_len == expected_len_ &&
                    std::memcmp(name, expected_.data(), name_len) == 0;
  return same ? HeaderResult::Ok : HeaderResult::WrongProject;
}

}  // namespace e4m::ota
