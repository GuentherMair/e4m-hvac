#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace e4m::auth {

using Digest = std::array<uint8_t, 32>;

// Non-owning byte range; also built from text (never relies on a NUL).
struct ByteView {
  const uint8_t* data = nullptr;
  size_t size = 0;

  constexpr ByteView() = default;
  constexpr ByteView(const uint8_t* d, size_t n) : data(d), size(n) {}
  ByteView(std::string_view s)
      : data(reinterpret_cast<const uint8_t*>(s.data())), size(s.size()) {}
  template <size_t N>
  ByteView(const std::array<uint8_t, N>& a) : data(a.data()), size(N) {}
};

// Glue backs this with mbedtls; tests with a software implementation.
class ICrypto {
 public:
  virtual ~ICrypto() = default;
  virtual Digest sha256(ByteView data) = 0;
  virtual Digest hmac_sha256(ByteView key, ByteView data) = 0;
  // First 32 output bytes (one PBKDF2 block). False on failure.
  virtual bool pbkdf2_hmac_sha256(ByteView password, ByteView salt,
                                  uint32_t iterations, Digest& out) = 0;
};

// Cryptographically secure bytes (glue: esp_random / mbedtls DRBG).
class IRandom {
 public:
  virtual ~IRandom() = default;
  virtual void fill(uint8_t* buf, size_t len) = 0;
};

}  // namespace e4m::auth
