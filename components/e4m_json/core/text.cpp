#include "text.hpp"

#include <cstring>

namespace e4m::json::detail {

size_t utf8_seq_len(const unsigned char* s, size_t n) {
  if (n == 0) return 0;
  const unsigned char c = s[0];
  if (c < 0x80) return 1;
  if (c >= 0xC2 && c <= 0xDF) {
    return (n >= 2 && (s[1] & 0xC0) == 0x80) ? 2 : 0;
  }
  if (c >= 0xE0 && c <= 0xEF) {
    if (n < 3 || (s[2] & 0xC0) != 0x80) return 0;
    const unsigned char lo = c == 0xE0 ? 0xA0 : 0x80;
    const unsigned char hi = c == 0xED ? 0x9F : 0xBF;
    return (s[1] >= lo && s[1] <= hi) ? 3 : 0;
  }
  if (c >= 0xF0 && c <= 0xF4) {
    if (n < 4 || (s[2] & 0xC0) != 0x80 || (s[3] & 0xC0) != 0x80) return 0;
    const unsigned char lo = c == 0xF0 ? 0x90 : 0x80;
    const unsigned char hi = c == 0xF4 ? 0x8F : 0xBF;
    return (s[1] >= lo && s[1] <= hi) ? 4 : 0;
  }
  return 0;
}

size_t utf8_encode(uint32_t cp, uint8_t out[4]) {
  if (cp < 0x80) {
    out[0] = static_cast<uint8_t>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<uint8_t>(0xC0 | (cp >> 6));
    out[1] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<uint8_t>(0xE0 | (cp >> 12));
    out[1] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
    out[2] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = static_cast<uint8_t>(0xF0 | (cp >> 18));
  out[1] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F));
  out[2] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
  out[3] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
  return 4;
}

Dec Decoder::hex4(size_t at, uint32_t& cp) {
  cp = 0;
  for (size_t k = 0; k < 4; ++k) {
    if (at + k >= n_) {
      return bad(quote_ends_ ? Dec::Truncated : Dec::BadEscape, n_);
    }
    const unsigned char c = s_[at + k];
    uint32_t d;
    if (c >= '0' && c <= '9') {
      d = c - '0';
    } else if (c >= 'a' && c <= 'f') {
      d = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'F') {
      d = c - 'A' + 10;
    } else {
      return bad(Dec::BadEscape, at + k);
    }
    cp = (cp << 4) | d;
  }
  return Dec::Ok;
}

Dec Decoder::next() {
  if (pos_ >= n_) {
    err_ = n_;
    return quote_ends_ ? Dec::Truncated : Dec::End;
  }
  const unsigned char c = s_[pos_];
  if (c == '"') {
    err_ = pos_;
    return quote_ends_ ? Dec::End : Dec::BadChar;
  }
  if (c < 0x20) return bad(Dec::BadChar, pos_);
  if (c != '\\') {
    const size_t l = utf8_seq_len(s_ + pos_, n_ - pos_);
    if (l == 0) return bad(Dec::BadUtf8, pos_);
    std::memcpy(unit_, s_ + pos_, l);
    len_ = l;
    pos_ += l;
    return Dec::Ok;
  }

  if (pos_ + 1 >= n_) {
    return bad(quote_ends_ ? Dec::Truncated : Dec::BadEscape, n_);
  }
  const unsigned char e = s_[pos_ + 1];
  uint32_t cp;
  size_t after = pos_ + 2;
  switch (e) {
    case '"': cp = '"'; break;
    case '\\': cp = '\\'; break;
    case '/': cp = '/'; break;
    case 'b': cp = 0x08; break;
    case 'f': cp = 0x0C; break;
    case 'n': cp = '\n'; break;
    case 'r': cp = '\r'; break;
    case 't': cp = '\t'; break;
    case 'u': {
      Dec d = hex4(pos_ + 2, cp);
      if (d != Dec::Ok) return d;
      after = pos_ + 6;
      if (cp >= 0xDC00 && cp <= 0xDFFF) return bad(Dec::BadSurrogate, pos_);
      if (cp >= 0xD800 && cp <= 0xDBFF) {
        if (after >= n_) {
          return bad(quote_ends_ ? Dec::Truncated : Dec::BadSurrogate,
                     quote_ends_ ? n_ : pos_);
        }
        if (s_[after] != '\\') return bad(Dec::BadSurrogate, pos_);
        if (after + 1 >= n_) {
          return bad(quote_ends_ ? Dec::Truncated : Dec::BadSurrogate,
                     quote_ends_ ? n_ : pos_);
        }
        if (s_[after + 1] != 'u') return bad(Dec::BadSurrogate, pos_);
        uint32_t lo;
        d = hex4(after + 2, lo);
        if (d != Dec::Ok) return d;
        if (lo < 0xDC00 || lo > 0xDFFF) return bad(Dec::BadSurrogate, pos_);
        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        after += 6;
      }
      break;
    }
    default:
      return bad(Dec::BadEscape, pos_ + 1);
  }
  len_ = utf8_encode(cp, unit_);
  pos_ = after;
  return Dec::Ok;
}

bool same_text(std::string_view a, std::string_view b) {
  if (a.find('\\') == std::string_view::npos &&
      b.find('\\') == std::string_view::npos) {
    return a == b;
  }
  Decoder da(a);
  Decoder db(b);
  for (;;) {
    const Dec ra = da.next();
    const Dec rb = db.next();
    if (ra != rb) return false;
    if (ra == Dec::End) return true;
    if (ra != Dec::Ok) return false;
    if (da.size() != db.size() ||
        std::memcmp(da.bytes(), db.bytes(), da.size()) != 0) {
      return false;
    }
  }
}

bool equals_plain(std::string_view raw, std::string_view plain) {
  if (raw.find('\\') == std::string_view::npos) return raw == plain;
  Decoder d(raw);
  size_t k = 0;
  Dec r;
  while ((r = d.next()) == Dec::Ok) {
    if (k + d.size() > plain.size() ||
        std::memcmp(plain.data() + k, d.bytes(), d.size()) != 0) {
      return false;
    }
    k += d.size();
  }
  return r == Dec::End && k == plain.size();
}

namespace {

unsigned char fold(unsigned char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + 32) : c;
}

}  // namespace

bool iequals_plain(std::string_view raw, std::string_view plain) {
  Decoder d(raw);
  size_t k = 0;
  Dec r;
  while ((r = d.next()) == Dec::Ok) {
    if (k + d.size() > plain.size()) return false;
    for (size_t b = 0; b < d.size(); ++b) {
      const unsigned char want = static_cast<unsigned char>(plain[k + b]);
      if (fold(d.bytes()[b]) != fold(want)) return false;
    }
    k += d.size();
  }
  return r == Dec::End && k == plain.size();
}

}  // namespace e4m::json::detail
