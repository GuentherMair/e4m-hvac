#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/auth/ports.hpp"

namespace e4m::auth {

// Reads every index 0..n-1 exactly once, in order, whatever the data is.
// The readers are a test seam; production uses ct_equal below.
template <class ReadA, class ReadB>
bool ct_equal_with(size_t n, ReadA read_a, ReadB read_b) {
  volatile uint8_t diff = 0;
  for (size_t i = 0; i < n; ++i) {
    diff = static_cast<uint8_t>(diff | (read_a(i) ^ read_b(i)));
  }
  return diff == 0;
}

// Lengths are public; contents are compared without early exit.
inline bool ct_equal(ByteView a, ByteView b) {
  if (a.size != b.size) return false;
  return ct_equal_with(
      a.size, [&](size_t i) { return a.data[i]; },
      [&](size_t i) { return b.data[i]; });
}

// Not optimised away, unlike a plain memset before a dead store.
inline void secure_zero(void* p, size_t n) {
  volatile uint8_t* v = static_cast<volatile uint8_t*>(p);
  for (size_t i = 0; i < n; ++i) v[i] = 0;
}

}  // namespace e4m::auth
