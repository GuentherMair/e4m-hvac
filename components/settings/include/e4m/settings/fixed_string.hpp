#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace e4m::settings {

// Bounded, heap-free text. The whole buffer is zeroed on set/clear so a
// shorter value never leaves old (possibly secret) bytes behind.
template <size_t N>
class FixedString {
  static_assert(N >= 1 && N <= 255, "length is stored in one byte");

 public:
  static constexpr size_t kCapacity = N;

  FixedString() = default;
  explicit FixedString(std::string_view s) { set(s); }

  // False and unchanged if `s` does not fit. Embedded NULs are kept.
  bool set(std::string_view s) {
    if (s.size() > N) return false;
    std::memset(data_, 0, sizeof data_);
    if (!s.empty()) std::memcpy(data_, s.data(), s.size());
    len_ = static_cast<uint8_t>(s.size());
    return true;
  }
  void clear() {
    std::memset(data_, 0, sizeof data_);
    len_ = 0;
  }

  std::string_view view() const { return std::string_view(data_, len_); }
  const char* c_str() const { return data_; }
  size_t size() const { return len_; }
  bool empty() const { return len_ == 0; }

  friend bool operator==(const FixedString& a, const FixedString& b) {
    return a.view() == b.view();
  }
  friend bool operator!=(const FixedString& a, const FixedString& b) {
    return !(a == b);
  }

 private:
  char data_[N + 1] = {};
  uint8_t len_ = 0;
};

}  // namespace e4m::settings
