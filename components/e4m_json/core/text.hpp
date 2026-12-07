#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace e4m::json::detail {

// Length (1-4) of the well-formed UTF-8 sequence at s[0..n), 0 if malformed.
// Rejects overlong forms, UTF-16 surrogates and code points above U+10FFFF.
size_t utf8_seq_len(const unsigned char* s, size_t n);
size_t utf8_encode(uint32_t cp, uint8_t out[4]);

enum class Dec : uint8_t {
  Ok,            // one code point decoded into bytes()
  End,           // closing quote (quote mode) or end of text (raw mode)
  Truncated,     // quote mode: text ended before the closing quote
  BadChar,       // raw control character, or a stray quote in raw mode
  BadEscape,     // unknown escape or bad \u digits
  BadSurrogate,  // unpaired \uD800..\uDFFF
  BadUtf8,
};

// Steps through the content of a JSON string one code point at a time.
// Quote mode scans text that continues past an unescaped closing quote.
class Decoder {
 public:
  Decoder(const char* s, size_t n, bool quote_ends)
      : s_(reinterpret_cast<const unsigned char*>(s)),
        n_(n),
        quote_ends_(quote_ends) {}
  explicit Decoder(std::string_view raw)
      : Decoder(raw.data(), raw.size(), false) {}

  Dec next();
  size_t pos() const { return pos_; }
  // Where the problem is, after any result other than Ok.
  size_t error_pos() const { return err_; }
  const uint8_t* bytes() const { return unit_; }
  size_t size() const { return len_; }

 private:
  Dec hex4(size_t at, uint32_t& cp);
  Dec bad(Dec d, size_t at) {
    err_ = at;
    return d;
  }

  const unsigned char* s_;
  size_t n_;
  bool quote_ends_;
  size_t pos_ = 0;
  size_t err_ = 0;
  uint8_t unit_[4] = {};
  size_t len_ = 0;
};

// Decoded equality of two raw string contents (escapes resolved).
bool same_text(std::string_view a, std::string_view b);
// Raw string content against plain UTF-8 text (no escapes in `plain`).
bool equals_plain(std::string_view raw, std::string_view plain);
// Same, folding ASCII letters of both sides to lower case.
bool iequals_plain(std::string_view raw, std::string_view plain);

}  // namespace e4m::json::detail
