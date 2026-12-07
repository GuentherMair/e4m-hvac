#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "e4m/net/ports.hpp"

namespace e4m::fakes {

// Returns the scripted values in order; the last one repeats forever.
class NetScriptedRandom final : public net::IRandom {
 public:
  explicit NetScriptedRandom(uint32_t constant = 200) : values_{constant} {}
  explicit NetScriptedRandom(std::vector<uint32_t> values)
      : values_(std::move(values)) {}

  void set_constant(uint32_t v) { values_ = {v}; pos_ = 0; }
  uint32_t next() override {
    uint32_t v = values_[pos_];
    if (pos_ + 1 < values_.size()) ++pos_;
    return v;
  }

 private:
  std::vector<uint32_t> values_;
  size_t pos_ = 0;
};

// Deterministic PRNG for fuzz tests (xorshift32, never zero state).
class NetXorShift final : public net::IRandom {
 public:
  explicit NetXorShift(uint32_t seed) : s_(seed ? seed : 0x9E3779B9u) {}
  uint32_t next() override {
    s_ ^= s_ << 13;
    s_ ^= s_ >> 17;
    s_ ^= s_ << 5;
    return s_;
  }
  uint32_t below(uint32_t n) { return next() % n; }

 private:
  uint32_t s_;
};

}  // namespace e4m::fakes
