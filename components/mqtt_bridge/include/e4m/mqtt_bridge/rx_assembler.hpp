#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/mqtt_bridge/engine_topic.hpp"
#include "e4m/mqtt_bridge/product_commands.hpp"

namespace e4m::mqtt_bridge {

// Reassembles one incoming message from the fragmented DATA events of
// esp-mqtt (topic only on the first fragment; offset and total on all).
// A payload over kMaxCommandBytes keeps kMaxCommandBytes + 1 bytes, which is
// enough for Bridge::on_message to count it as oversize and drop it.
class RxAssembler {
 public:
  static constexpr size_t kPayloadKeep = kMaxCommandBytes + 1;
  enum class Result : uint8_t {
    Pending,   // more fragments expected
    Complete,  // topic()/payload()/retained() are valid until clear()
    Dropped,   // inconsistent or unusable; the assembler is empty again
  };

  Result feed(std::string_view topic, std::string_view data, size_t offset,
              size_t total, bool retained);
  void clear();

  std::string_view topic() const { return {topic_.data(), topic_len_}; }
  std::string_view payload() const { return {payload_.data(), kept_}; }
  bool retained() const { return retained_; }
  bool active() const { return active_; }

 private:
  std::array<char, kMaxTopic> topic_{};
  std::array<char, kPayloadKeep> payload_{};
  size_t topic_len_ = 0;
  size_t kept_ = 0;
  size_t next_offset_ = 0;
  size_t total_ = 0;
  bool retained_ = false;
  bool topic_too_long_ = false;
  bool active_ = false;
};

}  // namespace e4m::mqtt_bridge
