#pragma once

#include <cstddef>
#include <cstdint>

namespace e4m::settings {

// Required: empty where a value is mandatory. Length: too long/short.
// Format: forbidden characters or shape. Range: outside numeric bounds or
// the allowed set. Cross: inconsistent with another field.
enum class ErrorCode : uint8_t { Range, Format, Length, Required, Cross };

struct FieldError {
  const char* field = "";  // string literal naming the offending field
  ErrorCode code = ErrorCode::Range;
};

// Fixed capacity; every group has fewer fields than kCapacity.
class Errors {
 public:
  static constexpr size_t kCapacity = 16;

  void add(const char* field, ErrorCode code) {
    if (count_ < kCapacity) items_[count_++] = FieldError{field, code};
  }
  bool empty() const { return count_ == 0; }
  size_t size() const { return count_; }
  const FieldError& operator[](size_t i) const { return items_[i]; }
  const FieldError* begin() const { return items_; }
  const FieldError* end() const { return items_ + count_; }
  bool has(const char* field, ErrorCode code) const;

 private:
  FieldError items_[kCapacity];
  size_t count_ = 0;
};

enum class Status : uint8_t { Ok, Invalid, ReadOnly, StoreFailed };

struct Result {
  Status status = Status::Ok;
  Errors errors;         // filled when status == Invalid
  bool changed = false;  // Ok and the stored value really differs now
  bool ok() const { return status == Status::Ok; }
};

// Outcome of loading one group; everything but Ok/Missing is worth a log line.
enum class LoadStatus : uint8_t {
  Ok,
  Missing,
  Oversized,
  Truncated,
  BadCrc,
  BadVersion,
  NewerVersion,
  BadPayload
};

inline bool is_fault(LoadStatus s) {
  return s != LoadStatus::Ok && s != LoadStatus::Missing;
}

const char* to_string(ErrorCode c);
const char* to_string(Status s);
const char* to_string(LoadStatus s);

}  // namespace e4m::settings
