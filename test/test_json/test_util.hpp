#pragma once

#include <unity.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

#include "e4m/json/json.hpp"

using namespace std::literals;

// Exact-size heap copy: ASan flags any read past the end of the input.
class Exact {
 public:
  explicit Exact(std::string_view s)
      : n_(s.size()), p_(new char[s.size() == 0 ? 1 : s.size()]) {
    for (size_t i = 0; i < n_; ++i) p_[i] = s[i];
  }
  std::string_view view() const { return std::string_view(p_.get(), n_); }

 private:
  size_t n_;
  std::unique_ptr<char[]> p_;
};

// Deterministic xorshift64*; the sequence must never depend on the platform.
class Rng {
 public:
  explicit Rng(uint64_t seed) : s_(seed ? seed : 1) {}
  uint64_t next() {
    s_ ^= s_ >> 12;
    s_ ^= s_ << 25;
    s_ ^= s_ >> 27;
    return s_ * 0x2545F4914F6CDD1Dull;
  }
  // Uniform enough for tests: below(n) in [0, n).
  uint32_t below(uint32_t n) { return static_cast<uint32_t>(next() >> 33) % n; }
  bool chance(uint32_t percent) { return below(100) < percent; }

 private:
  uint64_t s_;
};

inline std::string hex_of(std::string_view s) {
  std::string out;
  char b[4];
  for (unsigned char c : s) {
    std::snprintf(b, sizeof b, "%02x", c);
    out += b;
  }
  return out;
}

#define ASSERT_SV(expected, actual)                                         \
  do {                                                                      \
    const std::string_view e_ = (expected);                                 \
    const std::string_view a_ = (actual);                                   \
    if (e_ != a_) {                                                         \
      char m_[512];                                                         \
      std::snprintf(m_, sizeof m_, "want [%.*s] got [%.*s]",                \
                    static_cast<int>(e_.size() < 200 ? e_.size() : 200),    \
                    e_.data(),                                              \
                    static_cast<int>(a_.size() < 200 ? a_.size() : 200),    \
                    a_.data());                                             \
      TEST_FAIL_MESSAGE(m_);                                                \
    }                                                                       \
  } while (0)

// Fails with the case index and the input in hex.
#define CASE_FAIL(idx, text, why)                                           \
  do {                                                                      \
    char m_[600];                                                           \
    const std::string h_ = hex_of(text);                                    \
    std::snprintf(m_, sizeof m_, "case %d: %s | input hex %.400s",          \
                  static_cast<int>(idx), why, h_.c_str());                  \
    TEST_FAIL_MESSAGE(m_);                                                  \
  } while (0)
