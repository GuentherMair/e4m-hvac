#include "e4m/api/ota_upload.hpp"

#include "e4m/api/json_util.hpp"
#include "e4m/system/reboot.hpp"

namespace e4m::api {
namespace {

const char* header_field(ota::HeaderResult h) {
  switch (h) {
    case ota::HeaderResult::BadMagic: return "magic";
    case ota::HeaderResult::WrongChip: return "chip";
    case ota::HeaderResult::BadDescriptor: return "descriptor";
    case ota::HeaderResult::WrongProject: return "project";
    case ota::HeaderResult::NeedMore:
    case ota::HeaderResult::Ok: break;
  }
  return "image";
}

void note(ILog* log, LogLevel level, std::string_view text) {
  if (log != nullptr) log->line(level, text);
}

}  // namespace

bool OtaUpload::active() const {
  return session_ && session_->state() == OtaState::Receiving;
}

bool OtaUpload::ready() const { return !active() && !done_; }

bool OtaUpload::reject(ota::UploadResult r, Response& resp) {
  note(log_, LogLevel::Warn, "firmware upload rejected");
  switch (r) {
    case ota::UploadResult::Ok: break;
    case ota::UploadResult::MissingLength:
    case ota::UploadResult::TooLarge:
    case ota::UploadResult::Overrun:
      respond_error(resp, Err::TooLarge);
      return false;
    case ota::UploadResult::TooSmall:
      respond_error(resp, Err::Image, "size");
      return false;
    case ota::UploadResult::BadImage:
      respond_error(resp, Err::Image,
                    session_ ? header_field(session_->header_result())
                             : "image");
      return false;
    case ota::UploadResult::VerifyFailed:
      respond_error(resp, Err::Image, "verify");
      return false;
    case ota::UploadResult::BeginFailed:
      respond_error(resp, Err::NotReady);
      return false;
    case ota::UploadResult::WriteFailed:
      respond_error(resp, Err::Internal);
      return false;
    case ota::UploadResult::Truncated:
    case ota::UploadResult::Aborted:
      respond_error(resp, Err::Invalid);
      return false;
    case ota::UploadResult::WrongState:
      respond_error(resp, Err::Busy);
      return false;
  }
  respond_error(resp, Err::Internal);
  return false;
}

bool OtaUpload::begin(std::optional<uint64_t> content_length, Response& resp) {
  if (!ready()) {
    respond_error(resp, Err::Busy);
    return false;
  }
  session_.emplace(writer_, sink_, clock_, project_);
  const ota::UploadResult r = session_->begin(content_length);
  if (r != ota::UploadResult::Ok) return reject(r, resp);
  return true;
}

bool OtaUpload::feed(const uint8_t* data, size_t len, Response& resp) {
  if (!active()) {
    respond_error(resp, Err::Busy);
    return false;
  }
  if (len > 0 && data == nullptr) {
    session_->abort();
    return reject(ota::UploadResult::Aborted, resp);
  }
  const ota::UploadResult r = session_->feed(data, len);
  if (r != ota::UploadResult::Ok) return reject(r, resp);
  return true;
}

void OtaUpload::finish(Response& resp) {
  if (!active()) {
    respond_error(resp, Err::Busy);
    return;
  }
  const ota::UploadResult r = session_->finish();
  if (r != ota::UploadResult::Ok) {
    reject(r, resp);
    return;
  }
  done_ = true;
  note(log_, LogLevel::Info, "firmware accepted, rebooting");
  system_.request_reboot(RebootReason::Ota, kRebootDelayUs);
  respond_ok(resp, 202);
}

void OtaUpload::abort() {
  if (active()) session_->abort();
}

}  // namespace e4m::api
