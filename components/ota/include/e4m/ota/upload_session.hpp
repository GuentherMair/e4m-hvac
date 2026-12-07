#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/ota/image_header.hpp"
#include "e4m/ota/ports.hpp"
#include "e4m/ports.hpp"
#include "e4m/types.hpp"

namespace e4m::ota {

enum class UploadResult : uint8_t {
  Ok,
  MissingLength,  // Content-Length absent or 0
  TooSmall,       // cannot even hold the checked header
  TooLarge,       // does not fit the slot
  BadImage,       // see header_result()
  BeginFailed,
  WriteFailed,
  Overrun,        // more bytes than declared
  Truncated,      // finish() before all declared bytes arrived
  VerifyFailed,   // end() refused the image
  Aborted,        // peer went away
  WrongState,     // call out of order; session state unchanged
};

// One upload attempt (single use). The inactive slot is touched only after
// the image header is accepted. Any failure aborts the writer, so the running
// image stays selected, and the session never writes again.
class UploadSession {
 public:
  UploadSession(IOtaWriter& writer, IOtaStateSink& sink, const IClock& clock,
                std::string_view expected_project);

  UploadResult begin(std::optional<uint64_t> content_length);
  // `data` must be non-null when len > 0.
  UploadResult feed(const uint8_t* data, size_t len);
  UploadResult finish();
  void abort();

  OtaState state() const { return state_; }
  // First failure, Ok while none.
  UploadResult error() const { return error_; }
  HeaderResult header_result() const { return header_.result(); }
  uint64_t received() const { return received_; }
  uint64_t total() const { return total_; }
  uint8_t percent() const;

  // At most one Receiving update per second, and only on a >= 1 % change.
  static constexpr uint64_t kProgressIntervalUs = 1'000'000;

 private:
  UploadResult fail(UploadResult why);
  void emit(OtaState state);
  void report_progress();

  IOtaWriter& writer_;
  IOtaStateSink& sink_;
  const IClock& clock_;
  ImageHeaderCheck header_;

  OtaState state_ = OtaState::Idle;
  UploadResult error_ = UploadResult::Ok;
  uint64_t total_ = 0;
  uint64_t received_ = 0;
  bool accepted_ = false;        // header ok, writer opened
  bool writer_attempted_ = false;
  uint64_t last_emit_us_ = 0;
  uint8_t last_emit_pct_ = 0;
};

}  // namespace e4m::ota
