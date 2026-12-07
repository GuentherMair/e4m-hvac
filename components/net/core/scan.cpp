#include "e4m/net/scan.hpp"

#include <string_view>
#include <utility>

namespace e4m::net {
namespace {

// Strict UTF-8: no overlongs, no surrogates, max U+10FFFF.
bool valid_utf8(const uint8_t* s, size_t n) {
  size_t i = 0;
  while (i < n) {
    const uint8_t c = s[i];
    size_t extra;
    uint32_t cp;
    if (c < 0x80) {
      extra = 0;
      cp = c;
    } else if (c >= 0xC2 && c <= 0xDF) {
      extra = 1;
      cp = c & 0x1Fu;
    } else if (c >= 0xE0 && c <= 0xEF) {
      extra = 2;
      cp = c & 0x0Fu;
    } else if (c >= 0xF0 && c <= 0xF4) {
      extra = 3;
      cp = c & 0x07u;
    } else {
      return false;
    }
    if (extra != 0 && i + extra >= n) return false;
    for (size_t k = 1; k <= extra; ++k) {
      const uint8_t cc = s[i + k];
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3Fu);
    }
    const bool surrogate = cp >= 0xD800 && cp <= 0xDFFF;
    if (extra == 2 && (cp < 0x800 || surrogate)) return false;
    if (extra == 3 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
    i += extra + 1;
  }
  return true;
}

bool usable_ssid(const RawScanEntry& e) {
  if (e.ssid_len == 0 || e.ssid_len > e.ssid.size()) return false;
  for (size_t i = 0; i < e.ssid_len; ++i) {
    if (e.ssid[i] < 0x20 || e.ssid[i] == 0x7F) return false;
  }
  return valid_utf8(e.ssid.data(), e.ssid_len);
}

std::string_view ssid_view(const RawScanEntry& e) {
  return {reinterpret_cast<const char*>(e.ssid.data()), e.ssid_len};
}

// Strict total order: stronger first, then SSID bytes, so results do not
// depend on input order.
bool before(int8_t rssi_a, std::string_view ssid_a, int8_t rssi_b,
            std::string_view ssid_b) {
  if (rssi_a != rssi_b) return rssi_a > rssi_b;
  return ssid_a < ssid_b;
}

}  // namespace

ScanResult process_scan(const RawScanEntry* raw, size_t count) {
  ScanResult out;
  if (raw == nullptr) return out;
  for (size_t r = 0; r < count; ++r) {
    const RawScanEntry& e = raw[r];
    if (!usable_ssid(e)) continue;
    const std::string_view ssid = ssid_view(e);

    size_t existing = out.count;
    for (size_t i = 0; i < out.count; ++i) {
      if (out.items[i].ssid.view() == ssid) {
        existing = i;
        break;
      }
    }
    if (existing < out.count) {
      ScanEntry& cur = out.items[existing];
      const bool stronger = e.rssi > cur.rssi;
      const bool secure_tie =
          e.rssi == cur.rssi && e.secure && !cur.secure;
      if (!stronger && !secure_tie) continue;
      cur.rssi = e.rssi;
      cur.secure = e.secure;
      // Bubble towards the front to restore the order.
      for (size_t i = existing; i > 0; --i) {
        if (!before(out.items[i].rssi, out.items[i].ssid.view(),
                    out.items[i - 1].rssi, out.items[i - 1].ssid.view()))
          break;
        std::swap(out.items[i], out.items[i - 1]);
      }
      continue;
    }

    size_t pos = out.count;
    while (pos > 0 && before(e.rssi, ssid, out.items[pos - 1].rssi,
                             out.items[pos - 1].ssid.view()))
      --pos;
    if (pos >= kScanMaxEntries) continue;  // weaker than all 20 kept
    const size_t last =
        out.count < kScanMaxEntries ? out.count : kScanMaxEntries - 1;
    for (size_t i = last; i > pos; --i) out.items[i] = out.items[i - 1];
    out.items[pos].ssid.assign(ssid);
    out.items[pos].rssi = e.rssi;
    out.items[pos].secure = e.secure;
    if (out.count < kScanMaxEntries) ++out.count;
  }
  return out;
}

bool ScanLimiter::try_start(uint64_t now_us) {
  if (retry_after_us(now_us) != 0) return false;
  started_ = true;
  last_us_ = now_us;
  return true;
}

uint64_t ScanLimiter::retry_after_us(uint64_t now_us) const {
  if (!started_) return 0;
  const uint64_t elapsed = now_us >= last_us_ ? now_us - last_us_ : 0;
  return elapsed >= kScanMinIntervalUs ? 0 : kScanMinIntervalUs - elapsed;
}

}  // namespace e4m::net
