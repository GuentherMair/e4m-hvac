// Constant-time compare: no data-dependent control flow "by construction".
// The probe reader records every index the loop touches; the sequence must be
// identical (all indices, in order, once) wherever the first mismatch sits.
#include <unity.h>

#include <array>
#include <cstdint>
#include <vector>

#include "auth_test_util.hpp"
#include "e4m/auth/ct.hpp"
#include "e4m/auth/ports.hpp"

using namespace e4m::auth;

namespace {

struct Trace {
  std::vector<size_t> a_reads;
  std::vector<size_t> b_reads;
};

using Bytes32 = std::array<uint8_t, 32>;

bool run_probe(const Bytes32& a, const Bytes32& b, Trace& t) {
  return ct_equal_with(
      a.size(),
      [&](size_t i) {
        t.a_reads.push_back(i);
        return a[i];
      },
      [&](size_t i) {
        t.b_reads.push_back(i);
        return b[i];
      });
}

void test_ct_reads_every_byte_once_regardless_of_mismatch_position() {
  std::array<uint8_t, 32> a{};
  for (size_t i = 0; i < a.size(); ++i) a[i] = static_cast<uint8_t>(i * 7 + 1);

  Trace reference;
  TEST_ASSERT_TRUE(run_probe(a, a, reference));
  TEST_ASSERT_EQUAL_UINT32(32, reference.a_reads.size());
  for (size_t i = 0; i < 32; ++i) {
    TEST_ASSERT_EQUAL_UINT32(i, reference.a_reads[i]);
    TEST_ASSERT_EQUAL_UINT32(i, reference.b_reads[i]);
  }

  for (size_t pos = 0; pos < 32; ++pos) {
    std::array<uint8_t, 32> b = a;
    b[pos] ^= 0x01;
    Trace t;
    TEST_ASSERT_FALSE(run_probe(a, b, t));
    TEST_ASSERT_TRUE(t.a_reads == reference.a_reads);
    TEST_ASSERT_TRUE(t.b_reads == reference.b_reads);
  }
}

void test_ct_every_bit_and_value_difference_detected() {
  for (int bit = 0; bit < 8; ++bit) {
    const uint8_t a = 0x5a;
    const uint8_t b = static_cast<uint8_t>(a ^ (1u << bit));
    TEST_ASSERT_FALSE(ct_equal(ByteView(&a, 1), ByteView(&b, 1)));
  }
  for (int x = 0; x < 256; ++x) {
    for (int y = 0; y < 256; ++y) {
      const uint8_t a = static_cast<uint8_t>(x), b = static_cast<uint8_t>(y);
      TEST_ASSERT_EQUAL(x == y, ct_equal(ByteView(&a, 1), ByteView(&b, 1)));
    }
  }
}

void test_ct_empty_and_length_mismatch() {
  const uint8_t buf[4] = {1, 2, 3, 4};
  TEST_ASSERT_TRUE(ct_equal(ByteView(), ByteView()));
  TEST_ASSERT_TRUE(ct_equal(ByteView(buf, 0), ByteView(buf + 1, 0)));
  TEST_ASSERT_FALSE(ct_equal(ByteView(buf, 3), ByteView(buf, 4)));
  TEST_ASSERT_FALSE(ct_equal(ByteView(buf, 4), ByteView(buf, 0)));
  TEST_ASSERT_TRUE(ct_equal(ByteView(buf, 4), ByteView(buf, 4)));
}

void test_ct_text_with_embedded_nul() {
  const std::string a("ab\0cd", 5), b("ab\0ce", 5), c("ab\0cd", 5);
  TEST_ASSERT_FALSE(ct_equal(ByteView(std::string_view(a)),
                             ByteView(std::string_view(b))));
  TEST_ASSERT_TRUE(ct_equal(ByteView(std::string_view(a)),
                            ByteView(std::string_view(c))));
}

void test_secure_zero_clears() {
  uint8_t buf[16];
  for (auto& b : buf) b = 0xff;
  secure_zero(buf, sizeof buf);
  for (uint8_t b : buf) TEST_ASSERT_EQUAL_UINT8(0, b);
  secure_zero(nullptr, 0);
}

}  // namespace

void run_ct_tests() {
  RUN_TEST(test_ct_reads_every_byte_once_regardless_of_mismatch_position);
  RUN_TEST(test_ct_every_bit_and_value_difference_detected);
  RUN_TEST(test_ct_empty_and_length_mismatch);
  RUN_TEST(test_ct_text_with_embedded_nul);
  RUN_TEST(test_secure_zero_clears);
}
