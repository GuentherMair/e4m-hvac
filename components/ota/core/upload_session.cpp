#include "e4m/ota/upload_session.hpp"

namespace e4m::ota {

UploadSession::UploadSession(IOtaWriter& writer, IOtaStateSink& sink,
                             const IClock& clock,
                             std::string_view expected_project)
    : writer_(writer),
      sink_(sink),
      clock_(clock),
      header_(expected_project) {}

uint8_t UploadSession::percent() const {
  if (total_ == 0) return 0;
  // 64-bit: received * 100 would overflow 32 bits above 42 MB.
  return uint8_t(received_ * 100 / total_);
}

UploadResult UploadSession::begin(std::optional<uint64_t> content_length) {
  if (state_ != OtaState::Idle) return UploadResult::WrongState;
  if (!content_length || *content_length == 0) {
    return fail(UploadResult::MissingLength);
  }
  if (*content_length > writer_.slot_size()) {
    return fail(UploadResult::TooLarge);
  }
  if (*content_length < kHeaderBytesNeeded) {
    return fail(UploadResult::TooSmall);
  }
  total_ = *content_length;
  state_ = OtaState::Receiving;
  emit(OtaState::Receiving);
  return UploadResult::Ok;
}

UploadResult UploadSession::feed(const uint8_t* data, size_t len) {
  if (state_ == OtaState::Failed) return error_;
  if (state_ != OtaState::Receiving) return UploadResult::WrongState;
  if (len == 0) return UploadResult::Ok;
  if (len > total_ - received_) return fail(UploadResult::Overrun);

  const uint64_t new_received = received_ + len;
  if (!accepted_) {
    const size_t held_before = header_.held();
    const HeaderResult hr = header_.feed(data, len);
    if (hr == HeaderResult::NeedMore) {
      received_ = new_received;
      report_progress();
      return UploadResult::Ok;
    }
    if (hr != HeaderResult::Ok) return fail(UploadResult::BadImage);

    // Header accepted: only now is the slot opened and written.
    accepted_ = true;
    writer_attempted_ = true;
    if (!writer_.begin(size_t(total_))) return fail(UploadResult::BeginFailed);
    if (!writer_.write(header_.bytes(), header_.held())) {
      return fail(UploadResult::WriteFailed);
    }
    const size_t used = header_.held() - held_before;
    data += used;
    len -= used;
  }
  if (len > 0 && !writer_.write(data, len)) {
    return fail(UploadResult::WriteFailed);
  }
  received_ = new_received;
  report_progress();
  return UploadResult::Ok;
}

UploadResult UploadSession::finish() {
  if (state_ == OtaState::Failed) return error_;
  if (state_ != OtaState::Receiving) return UploadResult::WrongState;
  if (received_ != total_) return fail(UploadResult::Truncated);

  state_ = OtaState::Verifying;
  emit(OtaState::Verifying);
  if (!writer_.end()) return fail(UploadResult::VerifyFailed);
  state_ = OtaState::Done;
  emit(OtaState::Done);
  return UploadResult::Ok;
}

void UploadSession::abort() {
  if (state_ == OtaState::Receiving) fail(UploadResult::Aborted);
}

UploadResult UploadSession::fail(UploadResult why) {
  if (state_ == OtaState::Failed) return error_;
  error_ = why;
  state_ = OtaState::Failed;
  if (writer_attempted_) writer_.abort();
  emit(OtaState::Failed);
  return why;
}

void UploadSession::emit(OtaState state) {
  last_emit_us_ = clock_.now_us();
  last_emit_pct_ = state == OtaState::Verifying || state == OtaState::Done
                       ? uint8_t(100)
                       : percent();
  sink_.on_ota_state(state, last_emit_pct_);
}

void UploadSession::report_progress() {
  const uint8_t pct = percent();
  if (pct <= last_emit_pct_) return;
  if (clock_.now_us() - last_emit_us_ < kProgressIntervalUs) return;
  emit(OtaState::Receiving);
}

}  // namespace e4m::ota
