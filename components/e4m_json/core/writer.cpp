#include "e4m/json/writer.hpp"

#include <cmath>
#include <cstring>

#include "number.hpp"
#include "text.hpp"

namespace e4m::json {

Writer::Writer(char* buf, size_t capacity) : buf_(buf), cap_(capacity) {
  if (buf_ == nullptr || cap_ == 0) {
    cap_ = 0;
    err_ = WriteError::Overflow;
    return;
  }
  buf_[0] = '\0';
}

void Writer::reset() {
  len_ = 0;
  depth_ = 0;
  root_done_ = false;
  pending_key_ = false;
  err_ = WriteError::None;
  if (buf_ == nullptr || cap_ == 0) {
    err_ = WriteError::Overflow;
    return;
  }
  buf_[0] = '\0';
}

std::optional<std::string_view> Writer::finish() const {
  if (!complete()) return std::nullopt;
  return view();
}

bool Writer::fail(WriteError e) {
  if (err_ == WriteError::None) err_ = e;
  return false;
}

// Keeps one byte for the NUL, so the buffer is never written past cap_ - 1.
bool Writer::append(const char* p, size_t n) {
  if (err_ != WriteError::None) return false;
  if (n >= cap_ - len_) return fail(WriteError::Overflow);
  std::memcpy(buf_ + len_, p, n);
  len_ += n;
  buf_[len_] = '\0';
  return true;
}

// Places the comma and checks the grammar for the value about to be written.
bool Writer::begin_value() {
  if (err_ != WriteError::None) return false;
  if (depth_ == 0) {
    return root_done_ ? fail(WriteError::BadState) : true;
  }
  uint8_t& f = frame_[depth_ - 1];
  if ((f & kObject) != 0) {
    if (!pending_key_) return fail(WriteError::BadState);
    pending_key_ = false;
    return true;
  }
  if ((f & kHasItems) != 0 && !append(',')) return false;
  f |= kHasItems;
  return true;
}

bool Writer::write_string(std::string_view s) {
  static const char kHex[] = "0123456789abcdef";
  if (!append('"')) return false;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(s.data());
  const size_t n = s.size();
  size_t i = 0;
  while (i < n) {
    size_t run = i;
    while (run < n && p[run] >= 0x20 && p[run] < 0x80 && p[run] != '"' &&
           p[run] != '\\') {
      ++run;
    }
    if (run > i && !append(s.data() + i, run - i)) return false;
    i = run;
    if (i >= n) break;

    const unsigned char c = p[i];
    char esc[6];
    size_t len = 0;
    if (c >= 0x80) {
      const size_t l = detail::utf8_seq_len(p + i, n - i);
      if (l != 0) {
        if (!append(s.data() + i, l)) return false;
        i += l;
        continue;
      }
      static const char kReplacement[] = "\xEF\xBF\xBD";
      if (!append(kReplacement, 3)) return false;
      ++i;
      continue;
    }
    esc[len++] = '\\';
    switch (c) {
      case '"': esc[len++] = '"'; break;
      case '\\': esc[len++] = '\\'; break;
      case '\b': esc[len++] = 'b'; break;
      case '\f': esc[len++] = 'f'; break;
      case '\n': esc[len++] = 'n'; break;
      case '\r': esc[len++] = 'r'; break;
      case '\t': esc[len++] = 't'; break;
      default:
        esc[len++] = 'u';
        esc[len++] = '0';
        esc[len++] = '0';
        esc[len++] = kHex[c >> 4];
        esc[len++] = kHex[c & 0xF];
        break;
    }
    if (!append(esc, len)) return false;
    ++i;
  }
  return append('"');
}

bool Writer::begin_container(bool object) {
  if (err_ != WriteError::None) return false;
  if (depth_ >= kWriterMaxDepth) return fail(WriteError::DepthLimit);
  if (!begin_value()) return false;
  if (!append(object ? '{' : '[')) return false;
  frame_[depth_++] = object ? kObject : 0;
  return true;
}

bool Writer::end_container(bool object) {
  if (err_ != WriteError::None) return false;
  if (depth_ == 0 || ((frame_[depth_ - 1] & kObject) != 0) != object ||
      pending_key_) {
    return fail(WriteError::BadState);
  }
  if (!append(object ? '}' : ']')) return false;
  --depth_;
  if (depth_ == 0) root_done_ = true;
  return true;
}

Writer& Writer::begin_object() {
  begin_container(true);
  return *this;
}
Writer& Writer::end_object() {
  end_container(true);
  return *this;
}
Writer& Writer::begin_array() {
  begin_container(false);
  return *this;
}
Writer& Writer::end_array() {
  end_container(false);
  return *this;
}

Writer& Writer::key(std::string_view k) {
  if (err_ != WriteError::None) return *this;
  if (depth_ == 0 || (frame_[depth_ - 1] & kObject) == 0 || pending_key_) {
    fail(WriteError::BadState);
    return *this;
  }
  uint8_t& f = frame_[depth_ - 1];
  if ((f & kHasItems) != 0 && !append(',')) return *this;
  f |= kHasItems;
  if (write_string(k) && append(':')) pending_key_ = true;
  return *this;
}

Writer& Writer::value(std::string_view s) {
  if (begin_value() && write_string(s) && depth_ == 0) root_done_ = true;
  return *this;
}

Writer& Writer::value(const char* s) {
  if (s == nullptr) {
    fail(WriteError::BadState);
    return *this;
  }
  return value(std::string_view(s));
}

Writer& Writer::value(bool b) {
  if (begin_value() && append(b ? "true" : "false", b ? 4 : 5) &&
      depth_ == 0) {
    root_done_ = true;
  }
  return *this;
}

Writer& Writer::null() {
  if (begin_value() && append("null", 4) && depth_ == 0) root_done_ = true;
  return *this;
}

Writer& Writer::value(uint64_t v) {
  char tmp[24];
  const size_t n = detail::format_u64(v, tmp);
  if (begin_value() && append(tmp, n) && depth_ == 0) root_done_ = true;
  return *this;
}

Writer& Writer::value(int64_t v) {
  char tmp[24];
  size_t n = 0;
  uint64_t mag = static_cast<uint64_t>(v);
  if (v < 0) {
    tmp[n++] = '-';
    mag = ~mag + 1;
  }
  n += detail::format_u64(mag, tmp + n);
  if (begin_value() && append(tmp, n) && depth_ == 0) root_done_ = true;
  return *this;
}

Writer& Writer::value(float v, uint8_t max_decimals) {
  if (err_ != WriteError::None) return *this;
  if (!std::isfinite(v)) {
    fail(WriteError::NonFinite);
    return *this;
  }
  char tmp[detail::kFixedChars];
  const size_t n = detail::format_fixed(v, max_decimals, tmp);
  if (begin_value() && append(tmp, n) && depth_ == 0) root_done_ = true;
  return *this;
}

}  // namespace e4m::json
