#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "auth_fake_crypto.hpp"
#include "e4m/auth/ports.hpp"

namespace e4m::fakes {

// For api tests only: PBKDF2 replaced by one SHA-256 over
// password | salt | iterations, so hundreds of logins stay fast. The real
// derivation is proven against published vectors in test_auth.
class ApiFastCrypto final : public auth::ICrypto {
 public:
  auth::Digest sha256(auth::ByteView data) override {
    return soft_.sha256(data);
  }
  auth::Digest hmac_sha256(auth::ByteView key, auth::ByteView data) override {
    return soft_.hmac_sha256(key, data);
  }
  bool pbkdf2_hmac_sha256(auth::ByteView password, auth::ByteView salt,
                          uint32_t iterations, auth::Digest& out) override {
    if (iterations == 0) return false;
    std::vector<uint8_t> in;
    in.insert(in.end(), password.data, password.data + password.size);
    in.push_back(0xA5);
    in.insert(in.end(), salt.data, salt.data + salt.size);
    for (int i = 0; i < 4; ++i) in.push_back(uint8_t(iterations >> (8 * i)));
    out = soft_.sha256(auth::ByteView(in.data(), in.size()));
    return true;
  }

 private:
  auth::fakes::SoftCrypto soft_;
};

}  // namespace e4m::fakes
