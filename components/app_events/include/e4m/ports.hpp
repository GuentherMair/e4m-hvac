#pragma once

#include <cstdint>

namespace e4m {

// Ports shared by all cores; glue implements them with IDF, tests with fakes.
class IClock {
 public:
  virtual ~IClock() = default;
  virtual uint64_t now_us() const = 0;
};

}  // namespace e4m
