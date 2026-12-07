#include "e4m/mqtt_bridge/rx_assembler.hpp"

#include <algorithm>
#include <cstring>

namespace e4m::mqtt_bridge {

void RxAssembler::clear() {
  topic_len_ = 0;
  kept_ = 0;
  next_offset_ = 0;
  total_ = 0;
  retained_ = false;
  topic_too_long_ = false;
  active_ = false;
}

RxAssembler::Result RxAssembler::feed(std::string_view topic,
                                      std::string_view data, size_t offset,
                                      size_t total, bool retained) {
  if (offset == 0) {
    clear();
    active_ = true;
    total_ = total;
    retained_ = retained;
    if (topic.size() > topic_.size()) {
      topic_too_long_ = true;
    } else {
      std::memcpy(topic_.data(), topic.data(), topic.size());
      topic_len_ = topic.size();
    }
  } else if (!active_ || offset != next_offset_) {
    clear();  // continuation of nothing, or a gap
    return Result::Dropped;
  }

  if (data.size() > total_ || offset > total_ - data.size()) {
    clear();
    return Result::Dropped;
  }
  if (offset < kPayloadKeep) {
    const size_t n = std::min(data.size(), kPayloadKeep - offset);
    if (n > 0) std::memcpy(payload_.data() + offset, data.data(), n);
    kept_ = offset + n;
  }
  next_offset_ = offset + data.size();
  if (next_offset_ < total_) return Result::Pending;

  active_ = false;
  if (topic_too_long_) {
    clear();
    return Result::Dropped;
  }
  return Result::Complete;
}

}  // namespace e4m::mqtt_bridge
