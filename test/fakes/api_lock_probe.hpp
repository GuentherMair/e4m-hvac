#pragma once

#include <unity.h>

#include <functional>
#include <vector>

#include "e4m/api/ports.hpp"
#include "e4m/auth/ports.hpp"

namespace e4m::fakes {

// Stands for the glue: the request starts with the locks held.
class ApiFakeLocks final : public api::IRequestLocks {
 public:
  bool held = true;
  unsigned releases = 0;
  unsigned reacquires = 0;
  // Runs while the locks are released: another task getting its turn.
  std::function<void()> during_release;

  void release() override {
    TEST_ASSERT_TRUE_MESSAGE(held, "released twice");
    held = false;
    ++releases;
    if (during_release) during_release();
  }
  void reacquire() override {
    TEST_ASSERT_FALSE_MESSAGE(held, "reacquired while held");
    held = true;
    ++reacquires;
  }
};

// Delegates to a real crypto and notes whether the locks were held.
class ApiLockProbeCrypto final : public auth::ICrypto {
 public:
  ApiLockProbeCrypto(auth::ICrypto& inner, const ApiFakeLocks& locks)
      : inner_(inner), locks_(locks) {}

  std::vector<bool> held_at_pbkdf2;

  auth::Digest sha256(auth::ByteView d) override { return inner_.sha256(d); }
  auth::Digest hmac_sha256(auth::ByteView k, auth::ByteView d) override {
    return inner_.hmac_sha256(k, d);
  }
  bool pbkdf2_hmac_sha256(auth::ByteView pw, auth::ByteView salt,
                          uint32_t iterations, auth::Digest& out) override {
    held_at_pbkdf2.push_back(locks_.held);
    return inner_.pbkdf2_hmac_sha256(pw, salt, iterations, out);
  }
  bool ever_held() const {
    for (bool h : held_at_pbkdf2) {
      if (h) return true;
    }
    return false;
  }

 private:
  auth::ICrypto& inner_;
  const ApiFakeLocks& locks_;
};

}  // namespace e4m::fakes
