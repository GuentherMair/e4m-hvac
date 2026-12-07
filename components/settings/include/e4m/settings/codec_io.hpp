#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/settings/fixed_string.hpp"

namespace e4m::settings {

// Little-endian payload writer. Overflow is sticky; size() is then 0.
class Writer {
 public:
  Writer(uint8_t* out, size_t cap) : out_(out), cap_(cap) {}

  void u8(uint8_t v) {
    if (pos_ < cap_) {
      out_[pos_++] = v;
    } else {
      overflow_ = true;
    }
  }
  void boolean(bool v) { u8(v ? 1 : 0); }
  void u16(uint16_t v) {
    u8(static_cast<uint8_t>(v));
    u8(static_cast<uint8_t>(v >> 8));
  }
  void i16(int16_t v) { u16(static_cast<uint16_t>(v)); }
  void bytes(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) u8(p[i]);
  }
  template <size_t N>
  void str(const FixedString<N>& s) {
    u8(static_cast<uint8_t>(s.size()));
    bytes(reinterpret_cast<const uint8_t*>(s.c_str()), s.size());
  }

  bool ok() const { return !overflow_; }
  size_t size() const { return overflow_ ? 0 : pos_; }

 private:
  uint8_t* out_;
  size_t cap_;
  size_t pos_ = 0;
  bool overflow_ = false;
};

// Reader counterpart; every getter fails (and the reader stays failed) on
// underflow or an out-of-domain value.
class Reader {
 public:
  Reader(const uint8_t* p, size_t n) : p_(p), n_(n) {}

  bool u8(uint8_t& v) {
    if (!ok_ || pos_ >= n_) return fail();
    v = p_[pos_++];
    return true;
  }
  bool boolean(bool& v) {
    uint8_t b = 0;
    if (!u8(b) || b > 1) return fail();
    v = (b == 1);
    return true;
  }
  bool u16(uint16_t& v) {
    uint8_t lo = 0, hi = 0;
    if (!u8(lo) || !u8(hi)) return false;
    v = static_cast<uint16_t>(lo | (hi << 8));
    return true;
  }
  bool i16(int16_t& v) {
    uint16_t u = 0;
    if (!u16(u)) return false;
    v = static_cast<int16_t>(u);
    return true;
  }
  template <size_t N>
  bool str(FixedString<N>& s) {
    uint8_t len = 0;
    if (!u8(len) || len > N || len > n_ - pos_) return fail();
    s.set(std::string_view(reinterpret_cast<const char*>(p_ + pos_), len));
    pos_ += len;
    return true;
  }

  // True only if nothing failed and every byte was consumed.
  bool finished() const { return ok_ && pos_ == n_; }

 private:
  bool fail() {
    ok_ = false;
    return false;
  }

  const uint8_t* p_;
  size_t n_;
  size_t pos_ = 0;
  bool ok_ = true;
};

}  // namespace e4m::settings
