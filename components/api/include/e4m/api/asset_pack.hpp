#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/api/router.hpp"

// The embedded web assets: ONE binary blob built by tools/build_web.py (or
// assets/pack_assets.py for the placeholder). All integers little endian.
//   header : "E4MA", u8 version = 1, u8 0, u16 count
//   entry  : u32 path_off, u16 path_len, u8 type, u8 flags (bit0 gzip),
//            u32 data_off, u32 data_len            (16 bytes, `count` times)
//   then the path strings and the data; offsets count from the blob start.
// Paths start with '/', e.g. "/index.html", "/assets/app.js".
namespace e4m::api {

constexpr size_t kAssetPackMaxEntries = 24;
constexpr size_t kAssetPathMax = 96;
constexpr std::string_view kAssetIndexPath = "/index.html";

enum class AssetType : uint8_t {
  Html, Js, Css, Svg, Png, Ico, Json, Woff2, Text, Binary
};
constexpr uint8_t kAssetTypeCount = 10;

std::string_view content_type_of(AssetType t);

struct Asset {
  std::string_view path;
  AssetType type = AssetType::Binary;
  bool gzip = false;
  const uint8_t* data = nullptr;
  size_t size = 0;
  uint32_t etag = 0;  // FNV-1a of the stored bytes
};

// `"xxxxxxxx"` with quotes, NUL terminated.
struct EtagText {
  std::array<char, 11> buf{};
  std::string_view view() const { return {buf.data(), 10}; }
};
EtagText format_etag(uint32_t etag);

// True when an If-None-Match list (`*`, `"a", W/"b"`) names `etag`.
bool etag_matches(std::string_view if_none_match, uint32_t etag);

// A path that names a file: its last segment holds a '.'.
bool looks_like_file(std::string_view path);

class AssetPack {
 public:
  // Validates the whole blob; false leaves the pack empty. `blob` must
  // outlive the pack.
  bool open(const uint8_t* blob, size_t size);
  size_t count() const { return count_; }
  const Asset& at(size_t i) const { return assets_[i]; }

  // Exact path match. "/" maps to the index page.
  const Asset* find(std::string_view path) const;
  // The router's verdict: exact match, or for an SPA fallback the index
  // page unless the path looks like a file. nullptr = answer 404.
  const Asset* resolve(const AssetRequest& req) const;

 private:
  std::array<Asset, kAssetPackMaxEntries> assets_{};
  size_t count_ = 0;
};

}  // namespace e4m::api
