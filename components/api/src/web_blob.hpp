#pragma once

#include <cstddef>
#include <cstdint>

namespace e4m::api {

// The packed web assets (format: e4m/api/asset_pack.hpp). Defined by the
// generated assets/web_blob.cpp.
extern const uint8_t kWebBlob[];
extern const size_t kWebBlobSize;
// Language code the UI strings were built with (custom_ui_lang).
extern const char kWebLang[];

}  // namespace e4m::api
