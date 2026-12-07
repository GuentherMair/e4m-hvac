#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "e4m/auth/ports.hpp"

// Software SHA-256 / HMAC / PBKDF2 for host tests only. Validated against
// published vectors in test/test_auth/test_crypto_vectors.cpp.
namespace e4m::auth::fakes {

class Sha256 {
 public:
  Sha256() { reset(); }

  void reset() {
    static const uint32_t kInit[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                      0xa54ff53a, 0x510e527f, 0x9b05688c,
                                      0x1f83d9ab, 0x5be0cd19};
    std::memcpy(h_, kInit, sizeof h_);
    fill_ = 0;
    total_ = 0;
  }

  void update(const uint8_t* data, size_t len) {
    total_ += len;
    while (len > 0) {
      const size_t take = (64 - fill_ < len) ? 64 - fill_ : len;
      std::memcpy(buf_ + fill_, data, take);
      fill_ += take;
      data += take;
      len -= take;
      if (fill_ == 64) {
        compress(buf_);
        fill_ = 0;
      }
    }
  }
  void update(ByteView v) { update(v.data, v.size); }

  Digest finish() {
    const uint64_t bits = total_ * 8;
    const uint8_t pad = 0x80;
    update(&pad, 1);
    const uint8_t zero = 0;
    while (fill_ != 56) update(&zero, 1);
    uint8_t len_be[8];
    for (int i = 0; i < 8; ++i) {
      len_be[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
    }
    update(len_be, 8);
    Digest out{};
    for (size_t i = 0; i < 8; ++i) {
      out[4 * i] = static_cast<uint8_t>(h_[i] >> 24);
      out[4 * i + 1] = static_cast<uint8_t>(h_[i] >> 16);
      out[4 * i + 2] = static_cast<uint8_t>(h_[i] >> 8);
      out[4 * i + 3] = static_cast<uint8_t>(h_[i]);
    }
    return out;
  }

 private:
  static uint32_t rotr(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32 - n));
  }

  void compress(const uint8_t* p) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b,
        0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
        0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7,
        0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152,
        0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
        0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
        0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
        0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (size_t i = 0; i < 16; ++i) {
      w[i] = (uint32_t{p[4 * i]} << 24) | (uint32_t{p[4 * i + 1]} << 16) |
             (uint32_t{p[4 * i + 2]} << 8) | uint32_t{p[4 * i + 3]};
    }
    for (size_t i = 16; i < 64; ++i) {
      const uint32_t s0 =
          rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 =
          rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
    uint32_t e = h_[4], f = h_[5], g = h_[6], h = h_[7];
    for (size_t i = 0; i < 64; ++i) {
      const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const uint32_t ch = (e & f) ^ (~e & g);
      const uint32_t t1 = h + S1 + ch + K[i] + w[i];
      const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = S0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h_[0] += a;
    h_[1] += b;
    h_[2] += c;
    h_[3] += d;
    h_[4] += e;
    h_[5] += f;
    h_[6] += g;
    h_[7] += h;
  }

  uint32_t h_[8];
  uint8_t buf_[64];
  size_t fill_;
  uint64_t total_;
};

// HMAC with the key pads absorbed once, so PBKDF2 can copy the states.
class HmacSha256 {
 public:
  explicit HmacSha256(ByteView key) {
    uint8_t k[64] = {};
    if (key.size > 64) {
      Sha256 s;
      s.update(key);
      const Digest d = s.finish();
      std::memcpy(k, d.data(), d.size());
    } else if (key.size > 0) {
      std::memcpy(k, key.data, key.size);
    }
    uint8_t ipad[64], opad[64];
    for (size_t i = 0; i < 64; ++i) {
      ipad[i] = static_cast<uint8_t>(k[i] ^ 0x36);
      opad[i] = static_cast<uint8_t>(k[i] ^ 0x5c);
    }
    inner_.update(ipad, 64);
    outer_.update(opad, 64);
  }

  Digest mac(ByteView a, ByteView b = {}) const {
    Sha256 in = inner_;
    in.update(a);
    in.update(b);
    const Digest d = in.finish();
    Sha256 out = outer_;
    out.update(d.data(), d.size());
    return out.finish();
  }

 private:
  Sha256 inner_;
  Sha256 outer_;
};

class SoftCrypto final : public ICrypto {
 public:
  Digest sha256(ByteView data) override {
    Sha256 s;
    s.update(data);
    return s.finish();
  }

  Digest hmac_sha256(ByteView key, ByteView data) override {
    return HmacSha256(key).mac(data);
  }

  bool pbkdf2_hmac_sha256(ByteView password, ByteView salt,
                          uint32_t iterations, Digest& out) override {
    if (iterations == 0) return false;
    const HmacSha256 prf(password);
    const uint8_t block1[4] = {0, 0, 0, 1};
    Digest u = prf.mac(salt, ByteView(block1, 4));
    Digest t = u;
    for (uint32_t i = 1; i < iterations; ++i) {
      u = prf.mac(ByteView(u));
      for (size_t j = 0; j < t.size(); ++j) t[j] ^= u[j];
    }
    out = t;
    return true;
  }
};

// Decorator that counts calls, to prove rejected input does no hashing.
class CountingCrypto final : public ICrypto {
 public:
  explicit CountingCrypto(ICrypto& inner) : inner_(inner) {}

  Digest sha256(ByteView data) override {
    ++sha256_calls;
    return inner_.sha256(data);
  }
  Digest hmac_sha256(ByteView key, ByteView data) override {
    ++hmac_calls;
    return inner_.hmac_sha256(key, data);
  }
  bool pbkdf2_hmac_sha256(ByteView password, ByteView salt,
                          uint32_t iterations, Digest& out) override {
    ++pbkdf2_calls;
    last_iterations = iterations;
    return inner_.pbkdf2_hmac_sha256(password, salt, iterations, out);
  }

  int sha256_calls = 0;
  int hmac_calls = 0;
  int pbkdf2_calls = 0;
  uint32_t last_iterations = 0;

 private:
  ICrypto& inner_;
};

// SplitMix64 stream: deterministic, different on every call.
class FakeRandom final : public IRandom {
 public:
  explicit FakeRandom(uint64_t seed = 1) : state_(seed) {}

  void fill(uint8_t* buf, size_t len) override {
    ++fill_calls;
    bytes_requested += len;
    for (size_t i = 0; i < len; ++i) {
      if (left_ == 0) {
        word_ = next();
        left_ = 8;
      }
      buf[i] = static_cast<uint8_t>(word_);
      word_ >>= 8;
      --left_;
    }
  }

  int fill_calls = 0;
  size_t bytes_requested = 0;

 private:
  uint64_t next() {
    uint64_t z = (state_ += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
  }

  uint64_t state_;
  uint64_t word_ = 0;
  int left_ = 0;
};

// Replays a fixed byte script, wrapping at the end. A script as long as
// every request models a stuck generator.
class ScriptedRandom final : public IRandom {
 public:
  explicit ScriptedRandom(std::vector<uint8_t> script)
      : script_(std::move(script)) {}

  void fill(uint8_t* buf, size_t len) override {
    for (size_t i = 0; i < len; ++i) {
      buf[i] = script_.empty() ? 0 : script_[pos_ % script_.size()];
      ++pos_;
    }
  }

 private:
  std::vector<uint8_t> script_;
  size_t pos_ = 0;
};

}  // namespace e4m::auth::fakes
