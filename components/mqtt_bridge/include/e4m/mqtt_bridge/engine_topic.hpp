#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// Generic engine part: bounded text and topic building. No product topics.
namespace e4m::mqtt_bridge {

constexpr size_t kMaxBaseTemplate = 64;  // settings: mqtt.base_topic
constexpr size_t kMaxHostname = 32;
constexpr size_t kMaxBase = 96;          // after {host} expansion
constexpr size_t kMaxTopic = 160;
constexpr size_t kMaxDiscoveryPrefix = 32;

// Fixed-capacity text. Too long input leaves the object empty and false.
template <size_t N>
class FixedText {
 public:
  bool assign(std::string_view s) {
    len_ = 0;
    buf_[0] = '\0';
    return append(s);
  }
  bool append(std::string_view s) {
    if (s.size() > N - len_) {
      clear();
      return false;
    }
    for (char c : s) buf_[len_++] = c;
    buf_[len_] = '\0';
    return true;
  }
  void clear() {
    len_ = 0;
    buf_[0] = '\0';
  }
  std::string_view view() const { return std::string_view(buf_.data(), len_); }
  const char* c_str() const { return buf_.data(); }
  size_t size() const { return len_; }
  bool empty() const { return len_ == 0; }

 private:
  std::array<char, N + 1> buf_{};
  size_t len_ = 0;
};

enum class TopicError : uint8_t {
  None,
  Empty,
  TooLong,       // template or expansion over its bound
  BadHostname,   // not a DNS label of 1..32 [A-Za-z0-9-]
  BadChar,       // control, space, non-ASCII, + # $ { }
  BadPlaceholder,// `{` that does not start `{host}`
  BadSlash,      // leading, trailing or doubled '/'
};

// Printable ASCII without space and without the MQTT wildcards/`$`.
bool is_topic_char(char c);
// 1..kMaxHostname of [A-Za-z0-9-], no leading or trailing '-'.
bool valid_hostname(std::string_view s);
// Non-empty, <= max, only topic chars, no leading/trailing/doubled '/'.
TopicError check_topic_path(std::string_view s, size_t max);

// Expands every `{host}`; the result must pass check_topic_path(kMaxBase).
TopicError expand_base(std::string_view tmpl, std::string_view hostname,
                       FixedText<kMaxBase>& out);

// base + '/' + suffix (suffix without leading '/'). False on overflow.
bool join_topic(std::string_view base, std::string_view suffix,
                FixedText<kMaxTopic>& out);

}  // namespace e4m::mqtt_bridge
