#include "e4m/api/asset_pack.hpp"

namespace e4m::api {
namespace {

constexpr size_t kHeaderBytes = 8;
constexpr size_t kEntryBytes = 16;

uint32_t le16(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8);
}
uint32_t le32(const uint8_t* p) {
  return le16(p) | (le16(p + 2) << 16);
}

uint32_t fnv1a(const uint8_t* p, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 16777619u;
  }
  return h;
}

bool valid_path(std::string_view p) {
  if (p.size() < 2 || p.size() > kAssetPathMax || p[0] != '/') return false;
  for (char c : p) {
    if (c < 0x21 || c > 0x7E || c == '?' || c == '#' || c == '%' ||
        c == '\\') {
      return false;
    }
  }
  return p.find("..") == std::string_view::npos &&
         p.find("//") == std::string_view::npos && p.back() != '/';
}

bool in_range(uint32_t off, uint32_t len, size_t size) {
  return off <= size && len <= size - off;
}

}  // namespace

std::string_view content_type_of(AssetType t) {
  switch (t) {
    case AssetType::Html: return "text/html; charset=utf-8";
    case AssetType::Js: return "text/javascript; charset=utf-8";
    case AssetType::Css: return "text/css; charset=utf-8";
    case AssetType::Svg: return "image/svg+xml";
    case AssetType::Png: return "image/png";
    case AssetType::Ico: return "image/x-icon";
    case AssetType::Json: return "application/json";
    case AssetType::Woff2: return "font/woff2";
    case AssetType::Text: return "text/plain; charset=utf-8";
    case AssetType::Binary: break;
  }
  return "application/octet-stream";
}

EtagText format_etag(uint32_t etag) {
  static const char kHex[] = "0123456789abcdef";
  EtagText t;
  t.buf[0] = '"';
  for (int i = 0; i < 8; ++i) {
    t.buf[1 + i] = kHex[(etag >> (28 - 4 * i)) & 0xF];
  }
  t.buf[9] = '"';
  t.buf[10] = '\0';
  return t;
}

bool etag_matches(std::string_view list, uint32_t etag) {
  const EtagText want = format_etag(etag);
  size_t i = 0;
  while (i < list.size()) {
    while (i < list.size() &&
           (list[i] == ' ' || list[i] == '\t' || list[i] == ',')) {
      ++i;
    }
    size_t j = i;
    while (j < list.size() && list[j] != ',') ++j;
    size_t end = j;
    while (end > i && (list[end - 1] == ' ' || list[end - 1] == '\t')) --end;
    std::string_view item = list.substr(i, end - i);
    if (item == "*") return true;
    if (item.size() > 2 && item[0] == 'W' && item[1] == '/') {
      item.remove_prefix(2);
    }
    if (item == want.view()) return true;
    i = j;
  }
  return false;
}

bool looks_like_file(std::string_view path) {
  const size_t slash = path.rfind('/');
  const std::string_view last =
      slash == std::string_view::npos ? path : path.substr(slash + 1);
  return last.find('.') != std::string_view::npos;
}

bool AssetPack::open(const uint8_t* blob, size_t size) {
  count_ = 0;
  if (blob == nullptr || size < kHeaderBytes) return false;
  if (blob[0] != 'E' || blob[1] != '4' || blob[2] != 'M' || blob[3] != 'A' ||
      blob[4] != 1 || blob[5] != 0) {
    return false;
  }
  const size_t n = le16(blob + 6);
  if (n == 0 || n > kAssetPackMaxEntries) return false;
  if (size - kHeaderBytes < n * kEntryBytes) return false;

  std::array<Asset, kAssetPackMaxEntries> tmp{};
  for (size_t i = 0; i < n; ++i) {
    const uint8_t* e = blob + kHeaderBytes + i * kEntryBytes;
    const uint32_t p_off = le32(e);
    const uint32_t p_len = le16(e + 4);
    const uint8_t type = e[6];
    const uint8_t flags = e[7];
    const uint32_t d_off = le32(e + 8);
    const uint32_t d_len = le32(e + 12);
    if (type >= kAssetTypeCount || (flags & ~1u) != 0) return false;
    if (!in_range(p_off, p_len, size) || !in_range(d_off, d_len, size)) {
      return false;
    }
    const std::string_view path(reinterpret_cast<const char*>(blob + p_off),
                                p_len);
    if (!valid_path(path)) return false;
    for (size_t k = 0; k < i; ++k) {
      if (tmp[k].path == path) return false;
    }
    tmp[i] = Asset{path, static_cast<AssetType>(type), (flags & 1u) != 0,
                   blob + d_off, d_len, fnv1a(blob + d_off, d_len)};
  }
  assets_ = tmp;
  count_ = n;
  return true;
}

const Asset* AssetPack::find(std::string_view path) const {
  if (path == "/") path = kAssetIndexPath;
  for (size_t i = 0; i < count_; ++i) {
    if (assets_[i].path == path) return &assets_[i];
  }
  return nullptr;
}

const Asset* AssetPack::resolve(const AssetRequest& req) const {
  if (const Asset* a = find(req.path)) return a;
  if (!req.spa_fallback || looks_like_file(req.path)) return nullptr;
  return find(kAssetIndexPath);
}

}  // namespace e4m::api
