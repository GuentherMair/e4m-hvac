#include <unity.h>

#include <array>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "auth_fake_crypto.hpp"
#include "auth_test_util.hpp"
#include "e4m/auth/password.hpp"
#include "e4m/auth/ports.hpp"

using namespace e4m::auth;
using namespace e4m::auth::testutil;
using e4m::auth::fakes::CountingCrypto;
using e4m::auth::fakes::FakeRandom;
using e4m::auth::fakes::ScriptedRandom;
using e4m::auth::fakes::SoftCrypto;

namespace {

std::string mk(std::initializer_list<int> bytes) {
  std::string s;
  for (int b : bytes) s.push_back(static_cast<char>(b));
  return s;
}

// ---- policy ---------------------------------------------------------

struct PolicyCase {
  std::string pw;
  PolicyResult want;
  const char* name;
};

void test_policy_length_boundaries() {
  const PolicyCase cases[] = {
      {"", PolicyResult::TooShort, "empty"},
      {"a", PolicyResult::TooShort, "1"},
      {repeat('a', 7), PolicyResult::TooShort, "min-1"},
      {repeat('a', 8), PolicyResult::Ok, "min"},
      {repeat('a', 9), PolicyResult::Ok, "min+1"},
      {repeat('a', 63), PolicyResult::Ok, "max-1"},
      {repeat('a', 64), PolicyResult::Ok, "max"},
      {repeat('a', 65), PolicyResult::TooLong, "max+1"},
      {repeat('a', 4096), PolicyResult::TooLong, "4KB"},
      {repeat('a', 1u << 20), PolicyResult::TooLong, "1MB"},
  };
  for (const PolicyCase& c : cases) {
    TEST_ASSERT_EQUAL_MESSAGE(static_cast<int>(c.want),
                              static_cast<int>(check_password_policy(c.pw)),
                              c.name);
  }
}

// Length is measured in bytes: 4 x 2-byte characters are exactly 8.
void test_policy_counts_bytes_not_characters() {
  const std::string two = mk({0xC3, 0xA4});  // U+00E4
  TEST_ASSERT_EQUAL(PolicyResult::Ok,
                    check_password_policy(two + two + two + two));
  TEST_ASSERT_EQUAL(PolicyResult::TooShort,
                    check_password_policy(two + two + two));
  const std::string emoji = mk({0xF0, 0x9F, 0x98, 0x80});  // U+1F600
  TEST_ASSERT_EQUAL(PolicyResult::Ok, check_password_policy(emoji + emoji));
  std::string sixteen;
  for (int i = 0; i < 16; ++i) sixteen += emoji;
  TEST_ASSERT_EQUAL(PolicyResult::Ok, check_password_policy(sixteen));
  TEST_ASSERT_EQUAL(PolicyResult::TooLong,
                    check_password_policy(sixteen + "a"));
}

void test_policy_every_single_byte_value() {
  for (int b = 0; b < 256; ++b) {
    std::string pw = "abcdefg";
    pw.push_back(static_cast<char>(b));
    const bool printable = b >= 0x20 && b <= 0x7e;
    TEST_ASSERT_EQUAL_MESSAGE(
        printable ? static_cast<int>(PolicyResult::Ok)
                  : static_cast<int>(PolicyResult::BadChars),
        static_cast<int>(check_password_policy(pw)), "byte value");
  }
}

void test_policy_nul_anywhere_rejected() {
  for (size_t pos = 0; pos < 12; ++pos) {
    std::string pw = repeat('x', 12);
    pw[pos] = '\0';
    TEST_ASSERT_EQUAL(PolicyResult::BadChars, check_password_policy(pw));
  }
}

void test_policy_control_characters() {
  for (char c : {'\t', '\n', '\r', '\x01', '\x1b', '\x1f', '\x7f'}) {
    std::string pw = "abcd";
    pw.push_back(c);
    pw += "efgh";
    TEST_ASSERT_EQUAL(PolicyResult::BadChars, check_password_policy(pw));
  }
  TEST_ASSERT_EQUAL(PolicyResult::Ok, check_password_policy("a b c d e f"));
  TEST_ASSERT_EQUAL(PolicyResult::Ok, check_password_policy("        "));
}

void test_policy_utf8_validity() {
  const std::string pad = "abcdefgh";
  const PolicyCase cases[] = {
      {pad + mk({0xC3, 0xA4}), PolicyResult::Ok, "2-byte"},
      {pad + mk({0xE2, 0x82, 0xAC}), PolicyResult::Ok, "euro"},
      {pad + mk({0xF0, 0x9F, 0x98, 0x80}), PolicyResult::Ok, "emoji"},
      {pad + mk({0xC2, 0xA0}), PolicyResult::Ok, "nbsp"},
      {pad + mk({0xF4, 0x8F, 0xBF, 0xBF}), PolicyResult::Ok, "U+10FFFF"},
      {pad + mk({0xED, 0x9F, 0xBF}), PolicyResult::Ok, "U+D7FF"},
      {pad + mk({0xC0, 0x80}), PolicyResult::BadChars, "overlong NUL"},
      {pad + mk({0xC1, 0xBF}), PolicyResult::BadChars, "overlong 7F"},
      {pad + mk({0xE0, 0x80, 0x80}), PolicyResult::BadChars, "overlong 3"},
      {pad + mk({0xE0, 0x9F, 0xBF}), PolicyResult::BadChars, "overlong 3b"},
      {pad + mk({0xF0, 0x80, 0x80, 0x80}), PolicyResult::BadChars,
       "overlong 4"},
      {pad + mk({0xED, 0xA0, 0x80}), PolicyResult::BadChars, "surrogate"},
      {pad + mk({0xF4, 0x90, 0x80, 0x80}), PolicyResult::BadChars, ">10FFFF"},
      {pad + mk({0xF5, 0x80, 0x80, 0x80}), PolicyResult::BadChars, "F5"},
      {pad + mk({0xFF, 0xFF}), PolicyResult::BadChars, "FF"},
      {pad + mk({0x80, 0x80}), PolicyResult::BadChars, "stray cont"},
      {pad + mk({0xC3}), PolicyResult::BadChars, "truncated 2"},
      {pad + mk({0xE2, 0x82}), PolicyResult::BadChars, "truncated 3"},
      {pad + mk({0xF0, 0x9F, 0x98}), PolicyResult::BadChars, "truncated 4"},
      {pad + mk({0xC3, 0x41}), PolicyResult::BadChars, "bad continuation"},
      {pad + mk({0xC2, 0x80}), PolicyResult::BadChars, "C1 control 80"},
      {pad + mk({0xC2, 0x9F}), PolicyResult::BadChars, "C1 control 9F"},
  };
  for (const PolicyCase& c : cases) {
    TEST_ASSERT_EQUAL_MESSAGE(static_cast<int>(c.want),
                              static_cast<int>(check_password_policy(c.pw)),
                              c.name);
  }
}

// ---- make_record / verify ------------------------------------------

void test_record_matches_independent_pbkdf2_and_golden() {
  SoftCrypto crypto;
  std::vector<uint8_t> salt;
  for (uint8_t i = 0; i < 16; ++i) salt.push_back(i);
  ScriptedRandom rng(salt);

  const auto rec = make_record("correct horse", crypto, rng);
  TEST_ASSERT_TRUE(rec.has_value());
  TEST_ASSERT_EQUAL_UINT32(kDefaultIterations, rec->iterations);
  TEST_ASSERT_TRUE(kDefaultIterations >= 10000);
  TEST_ASSERT_EQUAL_MEMORY(salt.data(), rec->salt.data(), 16);
  // Value computed outside this code base with a reference PBKDF2.
  TEST_ASSERT_EQUAL_STRING(
      "e515070e0353a7db013961984b87babb9edccff4aadff4d081a0cfffc316e8bf",
      to_hex(rec->hash).c_str());
}

void test_record_salt_comes_from_rng_in_one_16_byte_request() {
  SoftCrypto crypto;
  FakeRandom rng(5);
  const auto a = make_record("password-one", crypto, rng);
  TEST_ASSERT_EQUAL_INT(1, rng.fill_calls);
  TEST_ASSERT_EQUAL_UINT32(16, rng.bytes_requested);
  const auto b = make_record("password-one", crypto, rng);
  TEST_ASSERT_TRUE(a && b);
  TEST_ASSERT_TRUE(a->salt != b->salt);
  TEST_ASSERT_TRUE(a->hash != b->hash);
}

void test_verify_accepts_only_the_exact_password() {
  SoftCrypto crypto;
  FakeRandom rng(9);
  const std::string pw = "Tr0ub4dor&3 xyz";
  const auto rec = make_record(pw, crypto, rng);
  TEST_ASSERT_TRUE(rec.has_value());
  TEST_ASSERT_TRUE(verify(*rec, pw, crypto));

  const std::string wrong[] = {
      "",
      "t",
      pw.substr(0, pw.size() - 1),
      pw + "x",
      pw + std::string(1, '\0'),
      std::string(1, '\0') + pw,
      "tr0ub4dor&3 xyz",
      "Tr0ub4dor&3 xyZ",
      " " + pw,
      pw + " ",
      repeat('a', 65),
      repeat('a', 100000),
  };
  for (const std::string& w : wrong) {
    TEST_ASSERT_FALSE(verify(*rec, w, crypto));
  }
}

void test_verify_embedded_nul_is_not_a_terminator() {
  SoftCrypto crypto;
  FakeRandom rng(2);
  const std::string with_nul("abcdefgh\0tail", 13);
  const auto rec = make_record(with_nul, crypto, rng);
  // NUL is not allowed by policy: no record can be made from it.
  TEST_ASSERT_FALSE(rec.has_value());

  const auto good = make_record("abcdefgh", crypto, rng);
  TEST_ASSERT_TRUE(good.has_value());
  TEST_ASSERT_FALSE(verify(*good, with_nul, crypto));
  TEST_ASSERT_TRUE(verify(*good, "abcdefgh", crypto));
}

void test_verify_each_flipped_record_byte_fails() {
  SoftCrypto crypto;
  FakeRandom rng(3);
  const auto rec = make_record("flip me please", crypto, rng);
  TEST_ASSERT_TRUE(rec.has_value());
  // Edges and middle only: every derivation costs a full PBKDF2 run.
  for (size_t i : {size_t{0}, size_t{15}, size_t{31}}) {
    PasswordRecord bad = *rec;
    bad.hash[i] ^= 0x80;
    TEST_ASSERT_FALSE(verify(bad, "flip me please", crypto));
  }
  for (size_t i : {size_t{0}, size_t{15}}) {
    PasswordRecord bad = *rec;
    bad.salt[i] ^= 0x01;
    TEST_ASSERT_FALSE(verify(bad, "flip me please", crypto));
  }
}

void test_make_record_rejects_policy_violations_without_hashing() {
  SoftCrypto base;
  CountingCrypto crypto(base);
  FakeRandom rng(1);
  TEST_ASSERT_FALSE(make_record("short", crypto, rng).has_value());
  TEST_ASSERT_FALSE(make_record(repeat('a', 65), crypto, rng).has_value());
  TEST_ASSERT_FALSE(make_record("tab\there!", crypto, rng).has_value());
  TEST_ASSERT_EQUAL_INT(0, crypto.pbkdf2_calls);
  TEST_ASSERT_EQUAL_INT(0, rng.fill_calls);
}

void test_make_record_iteration_bounds() {
  SoftCrypto base;
  CountingCrypto crypto(base);
  FakeRandom rng(1);
  TEST_ASSERT_FALSE(
      make_record("password1", crypto, rng, kMinIterations - 1).has_value());
  TEST_ASSERT_FALSE(make_record("password1", crypto, rng, 0).has_value());
  TEST_ASSERT_FALSE(
      make_record("password1", crypto, rng, kMaxIterations + 1).has_value());
  TEST_ASSERT_FALSE(make_record("password1", crypto, rng, 0xFFFFFFFFu)
                        .has_value());
  TEST_ASSERT_EQUAL_INT(0, crypto.pbkdf2_calls);

  const auto at_min = make_record("password1", crypto, rng, kMinIterations);
  TEST_ASSERT_TRUE(at_min.has_value());
  TEST_ASSERT_EQUAL_UINT32(kMinIterations, at_min->iterations);
  TEST_ASSERT_EQUAL_UINT32(kMinIterations, crypto.last_iterations);

  const auto more = make_record("password1", crypto, rng, kMinIterations + 1);
  TEST_ASSERT_TRUE(more.has_value());
  TEST_ASSERT_EQUAL_UINT32(kMinIterations + 1, more->iterations);
  TEST_ASSERT_TRUE(verify(*more, "password1", crypto));
}

void test_verify_refuses_out_of_range_records_without_hashing() {
  SoftCrypto base;
  CountingCrypto crypto(base);
  FakeRandom rng(1);
  const auto rec = make_record("password1", crypto, rng);
  TEST_ASSERT_TRUE(rec.has_value());
  const int before = crypto.pbkdf2_calls;
  for (uint32_t it : {0u, 1u, kMinIterations - 1, kMaxIterations + 1,
                      0xFFFFFFFFu}) {
    PasswordRecord bad = *rec;
    bad.iterations = it;
    TEST_ASSERT_FALSE(verify(bad, "password1", crypto));
  }
  TEST_ASSERT_EQUAL_INT(before, crypto.pbkdf2_calls);
}

void test_verify_overlong_attempt_does_no_hashing() {
  SoftCrypto base;
  CountingCrypto crypto(base);
  FakeRandom rng(1);
  const auto rec = make_record("password1", crypto, rng);
  const int before = crypto.pbkdf2_calls;
  TEST_ASSERT_FALSE(verify(*rec, repeat('a', kMaxPasswordLen + 1), crypto));
  TEST_ASSERT_EQUAL_INT(before, crypto.pbkdf2_calls);
  // Anything within the policy ceiling always costs a full derivation.
  TEST_ASSERT_FALSE(verify(*rec, "", crypto));
  TEST_ASSERT_FALSE(verify(*rec, "x", crypto));
  TEST_ASSERT_EQUAL_INT(before + 2, crypto.pbkdf2_calls);
}

void test_verify_fails_closed_when_crypto_fails() {
  struct FailingCrypto final : ICrypto {
    Digest sha256(ByteView) override { return {}; }
    Digest hmac_sha256(ByteView, ByteView) override { return {}; }
    bool pbkdf2_hmac_sha256(ByteView, ByteView, uint32_t,
                            Digest& out) override {
      out = {};  // all zero, like a record with a zero hash
      return false;
    }
  } failing;
  SoftCrypto crypto;
  FakeRandom rng(1);
  TEST_ASSERT_FALSE(make_record("password1", failing, rng).has_value());
  PasswordRecord zero;
  zero.iterations = kDefaultIterations;
  TEST_ASSERT_FALSE(verify(zero, "password1", failing));
}

void test_record_never_contains_the_password() {
  SoftCrypto crypto;
  FakeRandom rng(4);
  const std::string pw = "SuperSecretPassword";
  const auto rec = make_record(pw, crypto, rng);
  const auto blob = serialize(*rec);
  const std::string hay(blob.begin(), blob.end());
  TEST_ASSERT_TRUE(hay.find(pw) == std::string::npos);
  TEST_ASSERT_TRUE(hay.find(pw.substr(0, 4)) == std::string::npos);
}

// ---- serialization --------------------------------------------------

PasswordRecord sample_record() {
  PasswordRecord r;
  for (size_t i = 0; i < r.salt.size(); ++i) {
    r.salt[i] = static_cast<uint8_t>(i);
  }
  for (size_t i = 0; i < r.hash.size(); ++i) {
    r.hash[i] = static_cast<uint8_t>(0x20 + i);
  }
  r.iterations = 10000;  // 0x2710
  return r;
}

void test_serialize_fixed_layout() {
  const auto blob = serialize(sample_record());
  TEST_ASSERT_EQUAL_UINT32(52, blob.size());
  TEST_ASSERT_EQUAL_UINT32(kRecordSize, blob.size());
  for (size_t i = 0; i < 16; ++i) TEST_ASSERT_EQUAL_UINT8(i, blob[i]);
  for (size_t i = 0; i < 32; ++i) {
    TEST_ASSERT_EQUAL_UINT8(0x20 + i, blob[16 + i]);
  }
  // iterations: u32 little endian at offset 48
  TEST_ASSERT_EQUAL_UINT8(0x10, blob[48]);
  TEST_ASSERT_EQUAL_UINT8(0x27, blob[49]);
  TEST_ASSERT_EQUAL_UINT8(0x00, blob[50]);
  TEST_ASSERT_EQUAL_UINT8(0x00, blob[51]);
}

void test_serialize_round_trip() {
  PasswordRecord r = sample_record();
  for (uint32_t it : {kMinIterations, 12345u, 0x00010203u, kMaxIterations}) {
    r.iterations = it;
    const auto blob = serialize(r);
    const auto back = deserialize(blob.data(), blob.size());
    TEST_ASSERT_TRUE(back.has_value());
    TEST_ASSERT_TRUE(back->salt == r.salt);
    TEST_ASSERT_TRUE(back->hash == r.hash);
    TEST_ASSERT_EQUAL_UINT32(it, back->iterations);
  }
}

// One PBKDF2 round trip must stay far below the 10 s task watchdog (about
// 12 us per iteration with the SHA accelerator).
void test_iteration_cap_keeps_a_login_under_the_task_watchdog() {
  TEST_ASSERT_TRUE(kMaxIterations <= 100000u);
  TEST_ASSERT_TRUE(kDefaultIterations <= kMaxIterations);
  auto blob = serialize(sample_record());
  const uint32_t over = 100001u;
  for (int i = 0; i < 4; ++i) {
    blob[48 + i] = static_cast<uint8_t>(over >> (8 * i));
  }
  TEST_ASSERT_FALSE(deserialize(blob.data(), blob.size()).has_value());
}

void test_deserialize_rejects_wrong_length_every_size() {
  const auto blob = serialize(sample_record());
  std::vector<uint8_t> buf(200, 0);
  std::copy(blob.begin(), blob.end(), buf.begin());
  for (size_t len = 0; len <= 100; ++len) {
    const auto r = deserialize(buf.data(), len);
    TEST_ASSERT_EQUAL_MESSAGE(len == kRecordSize, r.has_value(), "length");
  }
  TEST_ASSERT_FALSE(deserialize(nullptr, 0).has_value());
  TEST_ASSERT_FALSE(deserialize(nullptr, 52).has_value());
}

void test_deserialize_iteration_bounds() {
  auto blob = serialize(sample_record());
  const struct {
    uint32_t it;
    bool ok;
  } cases[] = {
      {0, false},
      {1, false},
      {kMinIterations - 1, false},
      {kMinIterations, true},
      {kMinIterations + 1, true},
      {kMaxIterations - 1, true},
      {kMaxIterations, true},
      {kMaxIterations + 1, false},
      {0x7FFFFFFFu, false},
      {0xFFFFFFFFu, false},
  };
  for (const auto& c : cases) {
    for (int i = 0; i < 4; ++i) {
      blob[48 + i] = static_cast<uint8_t>(c.it >> (8 * i));
    }
    const auto r = deserialize(blob.data(), blob.size());
    TEST_ASSERT_EQUAL_MESSAGE(c.ok, r.has_value(), "iterations");
  }
}

// Erased flash reads as 0xFF everywhere; a fresh zeroed blob is also junk.
void test_deserialize_rejects_erased_and_zeroed_blobs() {
  const std::vector<uint8_t> ff(52, 0xFF), zero(52, 0x00);
  TEST_ASSERT_FALSE(deserialize(ff.data(), ff.size()).has_value());
  TEST_ASSERT_FALSE(deserialize(zero.data(), zero.size()).has_value());
}

// Deterministic garbage: never crashes, and accepted records are sane.
void test_deserialize_random_garbage() {
  FakeRandom rng(77);
  int accepted = 0;
  for (int n = 0; n < 5000; ++n) {
    uint8_t blob[kRecordSize];
    rng.fill(blob, sizeof blob);
    const auto r = deserialize(blob, sizeof blob);
    if (r) {
      ++accepted;
      TEST_ASSERT_TRUE(r->iterations >= kMinIterations &&
                       r->iterations <= kMaxIterations);
    }
  }
  TEST_ASSERT_TRUE(accepted < 5000);
}

}  // namespace

void run_password_tests() {
  RUN_TEST(test_policy_length_boundaries);
  RUN_TEST(test_policy_counts_bytes_not_characters);
  RUN_TEST(test_policy_every_single_byte_value);
  RUN_TEST(test_policy_nul_anywhere_rejected);
  RUN_TEST(test_policy_control_characters);
  RUN_TEST(test_policy_utf8_validity);
  RUN_TEST(test_record_matches_independent_pbkdf2_and_golden);
  RUN_TEST(test_record_salt_comes_from_rng_in_one_16_byte_request);
  RUN_TEST(test_verify_accepts_only_the_exact_password);
  RUN_TEST(test_verify_embedded_nul_is_not_a_terminator);
  RUN_TEST(test_verify_each_flipped_record_byte_fails);
  RUN_TEST(test_make_record_rejects_policy_violations_without_hashing);
  RUN_TEST(test_make_record_iteration_bounds);
  RUN_TEST(test_verify_refuses_out_of_range_records_without_hashing);
  RUN_TEST(test_verify_overlong_attempt_does_no_hashing);
  RUN_TEST(test_verify_fails_closed_when_crypto_fails);
  RUN_TEST(test_record_never_contains_the_password);
  RUN_TEST(test_serialize_fixed_layout);
  RUN_TEST(test_serialize_round_trip);
  RUN_TEST(test_iteration_cap_keeps_a_login_under_the_task_watchdog);
  RUN_TEST(test_deserialize_rejects_wrong_length_every_size);
  RUN_TEST(test_deserialize_iteration_bounds);
  RUN_TEST(test_deserialize_rejects_erased_and_zeroed_blobs);
  RUN_TEST(test_deserialize_random_garbage);
}
