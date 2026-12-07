#pragma once

#include <cstdint>

#include "e4m/ports.hpp"

namespace e4m::fakes {

class FakeClock final : public IClock {
 public:
  uint64_t now_us() const override { return now_us_; }
  void advance_us(uint64_t delta) { now_us_ += delta; }

 private:
  uint64_t now_us_ = 0;
};

}  // namespace e4m::fakes
