#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/api/http.hpp"
#include "e4m/api/ports.hpp"
#include "e4m/ota/upload_session.hpp"
#include "e4m/ports.hpp"

// PLATFORM: streaming adapter for POST /api/ota; the body is never buffered.
// The glue calls begin(Content-Length), feed() per chunk, finish(). A false
// return means `resp` is the final reply: send it and close the connection.
namespace e4m::api {

class OtaUpload {
 public:
  static constexpr uint64_t kRebootDelayUs = 1'000'000;

  // `project` is the expected project name in the image descriptor.
  OtaUpload(ota::IOtaWriter& writer, ota::IOtaStateSink& sink,
            const IClock& clock, ISystemControl& system, ILog* log,
            std::string_view project)
      : writer_(writer),
        sink_(sink),
        clock_(clock),
        system_(system),
        log_(log),
        project_(project) {}

  // False while an upload runs or after one succeeded (reboot pending).
  bool ready() const;
  bool active() const;

  bool begin(std::optional<uint64_t> content_length, Response& resp);
  bool feed(const uint8_t* data, size_t len, Response& resp);
  // Always fills resp: 202 on success, the mapped error otherwise.
  void finish(Response& resp);
  // The peer went away (no reply possible).
  void abort();

 private:
  bool reject(ota::UploadResult r, Response& resp);

  ota::IOtaWriter& writer_;
  ota::IOtaStateSink& sink_;
  const IClock& clock_;
  ISystemControl& system_;
  ILog* log_;
  std::string_view project_;
  std::optional<ota::UploadSession> session_;
  bool done_ = false;
};

}  // namespace e4m::api
