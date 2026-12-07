#include "e4m/auth/start.hpp"

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"

namespace e4m::auth {
namespace {

const char* const kTag = "auth";

// mbedtls rejects a null input even when the length is zero.
constexpr uint8_t kEmpty[1] = {0};

const uint8_t* nz(const uint8_t* p) { return p != nullptr ? p : kEmpty; }

const mbedtls_md_info_t* sha256_info() {
  return mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
}

Digest failed(const char* what, int rc) {
  ESP_LOGE(kTag, "%s failed: -0x%04x", what, static_cast<unsigned>(-rc));
  Digest d;
  esp_fill_random(d.data(), d.size());
  return d;
}

class MbedCrypto final : public ICrypto {
 public:
  Digest sha256(ByteView data) override {
    Digest out;
    const int rc =
        mbedtls_md(sha256_info(), nz(data.data), data.size, out.data());
    return rc == 0 ? out : failed("sha256", rc);
  }

  Digest hmac_sha256(ByteView key, ByteView data) override {
    Digest out;
    const int rc = mbedtls_md_hmac(sha256_info(), nz(key.data), key.size,
                                   nz(data.data), data.size, out.data());
    return rc == 0 ? out : failed("hmac", rc);
  }

  bool pbkdf2_hmac_sha256(ByteView password, ByteView salt,
                          uint32_t iterations, Digest& out) override {
    const int64_t started = esp_timer_get_time();
    const int rc = mbedtls_pkcs5_pbkdf2_hmac_ext(
        MBEDTLS_MD_SHA256, nz(password.data), password.size, nz(salt.data),
        salt.size, iterations, static_cast<uint32_t>(out.size()), out.data());
    if (rc != 0) {
      ESP_LOGE(kTag, "pbkdf2 failed: -0x%04x", static_cast<unsigned>(-rc));
      return false;
    }
    ESP_LOGI(kTag, "pbkdf2: %u iterations in %lld us",
             static_cast<unsigned>(iterations),
             static_cast<long long>(esp_timer_get_time() - started));
    return true;
  }
};

class EspRandom final : public IRandom {
 public:
  void fill(uint8_t* buf, size_t len) override { esp_fill_random(buf, len); }
};

}  // namespace

ICrypto& crypto() {
  static MbedCrypto instance;
  return instance;
}

IRandom& random() {
  static EspRandom instance;
  return instance;
}

}  // namespace e4m::auth
