// Validates the software crypto fake against published vectors:
// FIPS 180-4 / NIST SHA-256, RFC 4231 HMAC-SHA-256, RFC 6070-style and
// RFC 7914 PBKDF2-HMAC-SHA-256.
#include <unity.h>

#include <cstdint>
#include <string>
#include <vector>

#include "auth_fake_crypto.hpp"
#include "auth_test_util.hpp"
#include "e4m/auth/ports.hpp"

using namespace e4m::auth;
using namespace e4m::auth::testutil;
using e4m::auth::fakes::SoftCrypto;

namespace {

struct ShaCase {
  std::string msg;
  const char* hex;
};

void check_sha(const ShaCase& c) {
  SoftCrypto crypto;
  TEST_ASSERT_EQUAL_STRING(c.hex, to_hex(crypto.sha256(bytes(c.msg))).c_str());
}

void test_sha256_nist_vectors() {
  const ShaCase cases[] = {
      {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
      {"abc",
       "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
      {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
       "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
      {"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijkl"
       "mnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
       "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1"},
  };
  for (const ShaCase& c : cases) check_sha(c);
}

void test_sha256_million_a() {
  SoftCrypto crypto;
  fakes::Sha256 s;
  const std::string block(1000, 'a');
  for (int i = 0; i < 1000; ++i) s.update(bytes(block));
  TEST_ASSERT_EQUAL_STRING(
      "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
      to_hex(s.finish()).c_str());
}

// Padding edge cases: 55/56 (length field spills), 63/64/65 (block edge).
void test_sha256_padding_boundaries() {
  const struct {
    size_t n;
    const char* hex;
  } cases[] = {
      {55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"},
      {56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
      {57, "f13b2d724659eb3bf47f2dd6af1accc87b81f09f59f2b75e5c0bed6589dfe8c6"},
      {63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"},
      {64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
      {65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"},
      {119, "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb"},
      {120, "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c"},
      {127, "c57e9278af78fa3cab38667bef4ce29d783787a2f731d4e12200270f0c32320a"},
      {128, "6836cf13bac400e9105071cd6af47084dfacad4e5e302c94bfed24e013afb73e"},
  };
  for (const auto& c : cases) check_sha({repeat('a', c.n), c.hex});
}

// Splitting the input at every position must not change the digest.
void test_sha256_incremental_equals_oneshot() {
  const std::string msg = repeat('x', 150);
  SoftCrypto crypto;
  const Digest want = crypto.sha256(bytes(msg));
  for (size_t cut = 0; cut <= msg.size(); ++cut) {
    fakes::Sha256 s;
    s.update(reinterpret_cast<const uint8_t*>(msg.data()), cut);
    s.update(reinterpret_cast<const uint8_t*>(msg.data()) + cut,
             msg.size() - cut);
    TEST_ASSERT_TRUE(want == s.finish());
  }
}

struct HmacCase {
  std::vector<uint8_t> key;
  std::vector<uint8_t> data;
  const char* hex;
};

void test_hmac_rfc4231() {
  std::vector<uint8_t> seq25;
  for (uint8_t i = 1; i <= 25; ++i) seq25.push_back(i);
  const std::string big_key = repeat('\xaa', 131);
  const std::string tc7_data =
      "This is a test using a larger than block-size key and a larger than "
      "block-size data. The key needs to be hashed before being used by the "
      "HMAC algorithm.";
  const std::string tc6_data =
      "Test Using Larger Than Block-Size Key - Hash Key First";

  const HmacCase cases[] = {
      {std::vector<uint8_t>(20, 0x0b), from_hex("4869205468657265"),
       "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"},
      {from_hex("4a656665"),
       from_hex("7768617420646f2079612077616e7420666f72206e6f7468696e673f"),
       "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
      {std::vector<uint8_t>(20, 0xaa), std::vector<uint8_t>(50, 0xdd),
       "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"},
      {seq25, std::vector<uint8_t>(50, 0xcd),
       "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b"},
      {std::vector<uint8_t>(big_key.begin(), big_key.end()),
       std::vector<uint8_t>(tc6_data.begin(), tc6_data.end()),
       "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"},
      {std::vector<uint8_t>(big_key.begin(), big_key.end()),
       std::vector<uint8_t>(tc7_data.begin(), tc7_data.end()),
       "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2"},
  };
  SoftCrypto crypto;
  for (const HmacCase& c : cases) {
    const Digest d = crypto.hmac_sha256(bytes(c.key),
                                        bytes(c.data));
    TEST_ASSERT_EQUAL_STRING(c.hex, to_hex(d).c_str());
  }
}

// RFC 4231 test case 5 is truncated to 128 bits: compare the prefix.
void test_hmac_rfc4231_truncated() {
  SoftCrypto crypto;
  const std::vector<uint8_t> key(20, 0x0c);
  const std::string msg = "Test With Truncation";
  const Digest d = crypto.hmac_sha256(bytes(key), bytes(msg));
  TEST_ASSERT_EQUAL_STRING("a3b6167473100ee06e0c796c2955552b",
                           to_hex(d.data(), 16).c_str());
}

void test_hmac_empty_key_and_data() {
  SoftCrypto crypto;
  const Digest d = crypto.hmac_sha256(ByteView(), ByteView());
  TEST_ASSERT_EQUAL_STRING(
      "b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad",
      to_hex(d).c_str());
}

struct PbkdfCase {
  std::string pw;
  std::string salt;
  uint32_t iters;
  const char* hex32;  // first 32 bytes of the derived key
};

void test_pbkdf2_published_vectors() {
  const PbkdfCase cases[] = {
      // RFC 7914 section 11 (first block of the 64-byte output).
      {"passwd", "salt", 1,
       "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"},
      {"Password", "NaCl", 80000,
       "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"},
      // RFC 6070 inputs with SHA-256 outputs (widely published).
      {"password", "salt", 1,
       "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"},
      {"password", "salt", 2,
       "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43"},
      {"password", "salt", 4096,
       "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"},
      // Salt longer than one HMAC block fragment.
      {"passwordPASSWORDpassword", "saltSALTsaltSALTsaltSALTsaltSALTsalt",
       4096,
       "348c89dbcbd32b2f32d814b8116e84cf2b17347ebc1800181c4e2a1fb8dd53e1"},
      // Empty password.
      {"", "salt", 1,
       "f135c27993baf98773c5cdb40a5706ce6a345cde61b000a67858650cd6a324d7"},
  };
  SoftCrypto crypto;
  for (const PbkdfCase& c : cases) {
    Digest out{};
    TEST_ASSERT_TRUE(crypto.pbkdf2_hmac_sha256(bytes(c.pw), bytes(c.salt),
                                               c.iters, out));
    TEST_ASSERT_EQUAL_STRING(c.hex32, to_hex(out).c_str());
  }
}

// Embedded NUL bytes in password and salt (RFC 6070 case 6, 16 bytes).
void test_pbkdf2_embedded_nul() {
  SoftCrypto crypto;
  const std::string pw("pass\0word", 9);
  const std::string salt("sa\0lt", 5);
  Digest out{};
  TEST_ASSERT_TRUE(
      crypto.pbkdf2_hmac_sha256(bytes(pw), bytes(salt), 4096, out));
  TEST_ASSERT_EQUAL_STRING("89b69d0516f829893c696226650a8687",
                           to_hex(out.data(), 16).c_str());
}

// Golden for the exact shape the product uses (16-byte salt, 10000 iters).
void test_pbkdf2_product_shape() {
  SoftCrypto crypto;
  uint8_t salt[16];
  for (uint8_t i = 0; i < 16; ++i) salt[i] = i;
  Digest out{};
  TEST_ASSERT_TRUE(crypto.pbkdf2_hmac_sha256(
      bytes("correct horse"), ByteView(salt, 16), 10000, out));
  TEST_ASSERT_EQUAL_STRING(
      "e515070e0353a7db013961984b87babb9edccff4aadff4d081a0cfffc316e8bf",
      to_hex(out).c_str());
}

void test_pbkdf2_zero_iterations_fails() {
  SoftCrypto crypto;
  Digest out{};
  TEST_ASSERT_FALSE(crypto.pbkdf2_hmac_sha256(bytes("p"), bytes("s"), 0, out));
}

void test_fake_random_is_deterministic_and_varies() {
  fakes::FakeRandom a(7), b(7), c(8);
  uint8_t x[32], y[32], z[32], x2[32];
  a.fill(x, 32);
  b.fill(y, 32);
  c.fill(z, 32);
  a.fill(x2, 32);
  TEST_ASSERT_EQUAL_MEMORY(x, y, 32);
  TEST_ASSERT_TRUE(std::memcmp(x, z, 32) != 0);
  TEST_ASSERT_TRUE(std::memcmp(x, x2, 32) != 0);
}

}  // namespace

void run_crypto_vectors_tests() {
  RUN_TEST(test_sha256_nist_vectors);
  RUN_TEST(test_sha256_million_a);
  RUN_TEST(test_sha256_padding_boundaries);
  RUN_TEST(test_sha256_incremental_equals_oneshot);
  RUN_TEST(test_hmac_rfc4231);
  RUN_TEST(test_hmac_rfc4231_truncated);
  RUN_TEST(test_hmac_empty_key_and_data);
  RUN_TEST(test_pbkdf2_published_vectors);
  RUN_TEST(test_pbkdf2_embedded_nul);
  RUN_TEST(test_pbkdf2_product_shape);
  RUN_TEST(test_pbkdf2_zero_iterations_fails);
  RUN_TEST(test_fake_random_is_deterministic_and_varies);
}
