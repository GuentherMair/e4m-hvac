#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>

namespace e4m::json {

enum class WriteError : uint8_t {
  None,
  Overflow,    // buffer too small, null or zero-sized
  BadState,    // call not valid here: value without key, key in array, ...
  NonFinite,   // NaN or infinity passed to value(float, n)
  DepthLimit,  // more than kWriterMaxDepth open containers
};

constexpr size_t kWriterMaxDepth = 16;
// value(float, n) clamps n to this; more digits than a float holds are noise.
constexpr uint8_t kMaxDecimals = 9;

// Writes one JSON value into a caller buffer. No allocation. The first error
// is sticky: later calls write nothing. Output is always NUL-terminated and
// never exceeds the buffer; it is a valid document only if complete().
class Writer {
  // Integers other than bool, char and the two exact overloads below.
  template <typename T>
  struct is_plain_integer
      : std::bool_constant<std::is_integral_v<T> && !std::is_same_v<T, bool> &&
                           !std::is_same_v<T, char> &&
                           !std::is_same_v<T, int64_t> &&
                           !std::is_same_v<T, uint64_t>> {};

 public:
  Writer(char* buf, size_t capacity);
  template <size_t N>
  explicit Writer(char (&buf)[N]) : Writer(buf, N) {}
  template <size_t N>
  explicit Writer(std::array<char, N>& buf) : Writer(buf.data(), N) {}
  Writer(const Writer&) = delete;
  Writer& operator=(const Writer&) = delete;

  Writer& begin_object();
  Writer& end_object();
  Writer& begin_array();
  Writer& end_array();
  // Only inside an object, and each key needs exactly one value.
  Writer& key(std::string_view k);

  // Full escaping. Malformed UTF-8 bytes become U+FFFD, so output is always
  // valid UTF-8 and parses with the reader.
  Writer& value(std::string_view s);
  Writer& value(const char* s);
  Writer& value(bool b);
  Writer& value(int64_t v);
  Writer& value(uint64_t v);
  template <typename T,
            std::enable_if_t<is_plain_integer<T>::value, int> = 0>
  Writer& value(T v) {
    if constexpr (std::is_signed_v<T>) {
      return value(static_cast<int64_t>(v));
    } else {
      return value(static_cast<uint64_t>(v));
    }
  }
  // Fixed notation, never scientific. Rounds half away from zero on the exact
  // binary value, trims trailing zeros but keeps one: 22 -> 22.0, 8.64 -> 8.6.
  // NaN/inf set NonFinite and write nothing: omit such fields.
  Writer& value(float v, uint8_t max_decimals);
  Writer& null();

  // Bare floating point is deleted: the precision must be explicit.
  Writer& value(float) = delete;
  Writer& value(double) = delete;

  bool ok() const { return err_ == WriteError::None; }
  WriteError error() const { return err_; }
  // Bytes written so far, excluding the NUL.
  size_t size() const { return len_; }
  size_t capacity() const { return cap_; }
  // Written prefix; a document only when complete().
  std::string_view view() const { return std::string_view(buf_, len_); }
  const char* c_str() const { return buf_; }
  size_t depth() const { return depth_; }
  // No error, every container closed, exactly one root value written.
  bool complete() const { return ok() && depth_ == 0 && root_done_; }
  std::optional<std::string_view> finish() const;
  // Empties the buffer and clears errors.
  void reset();

 private:
  static constexpr uint8_t kObject = 1;
  static constexpr uint8_t kHasItems = 2;

  bool fail(WriteError e);
  bool append(const char* p, size_t n);
  bool append(char c) { return append(&c, 1); }
  bool begin_value();
  bool write_string(std::string_view s);
  bool begin_container(bool object);
  bool end_container(bool object);

  char* buf_;
  size_t cap_;
  size_t len_ = 0;
  WriteError err_ = WriteError::None;
  uint8_t depth_ = 0;
  bool root_done_ = false;
  bool pending_key_ = false;
  uint8_t frame_[kWriterMaxDepth] = {};
};

}  // namespace e4m::json
