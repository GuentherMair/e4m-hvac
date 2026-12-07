#include <unity.h>

#include <array>
#include <cstdint>
#include <cstring>

#include "e4m/settings/blob.hpp"
#include "e4m/settings/crc32.hpp"

using namespace e4m::settings;

static void test_crc32_check_value() {
  const char* s = "123456789";
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926u,
                          crc32(reinterpret_cast<const uint8_t*>(s), 9));
}

static void test_crc32_empty_and_zero_bytes() {
  TEST_ASSERT_EQUAL_HEX32(0u, crc32(nullptr, 0));
  const uint8_t zeros[4] = {0, 0, 0, 0};
  TEST_ASSERT_EQUAL_HEX32(0x2144DF1Cu, crc32(zeros, 4));
}

static void test_seal_then_open_round_trip() {
  uint8_t buf[16];
  buf[0] = 3;  // version
  buf[1] = 0xAA;
  buf[2] = 0xBB;
  const size_t total = seal_blob(buf, 3, sizeof buf);
  TEST_ASSERT_EQUAL_UINT32(3 + 4, total);
  const BlobView v = open_blob(buf, total);
  TEST_ASSERT_EQUAL(static_cast<int>(LoadStatus::Ok),
                    static_cast<int>(v.status));
  TEST_ASSERT_EQUAL_UINT8(3, v.version);
  TEST_ASSERT_EQUAL_UINT32(2, v.payload_len);
  TEST_ASSERT_EQUAL_HEX8(0xAA, v.payload[0]);
  TEST_ASSERT_EQUAL_HEX8(0xBB, v.payload[1]);
}

static void test_seal_refuses_overflow() {
  uint8_t buf[6];
  buf[0] = 1;
  TEST_ASSERT_EQUAL_UINT32(0, seal_blob(buf, 3, sizeof buf));
}

static void test_open_rejects_short_input() {
  uint8_t buf[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  for (size_t n = 0; n < kBlobOverhead; ++n) {
    TEST_ASSERT_EQUAL(static_cast<int>(LoadStatus::Truncated),
                      static_cast<int>(open_blob(buf, n).status));
  }
}

static void test_open_detects_flip_at_every_position() {
  uint8_t good[12];
  good[0] = 1;
  for (size_t i = 1; i < 8; ++i) good[i] = static_cast<uint8_t>(i * 37);
  const size_t total = seal_blob(good, 8, sizeof good);
  TEST_ASSERT_EQUAL_UINT32(12, total);
  for (size_t pos = 0; pos < total; ++pos) {
    for (uint8_t mask : {uint8_t{0x01}, uint8_t{0x80}, uint8_t{0xFF}}) {
      uint8_t bad[12];
      std::memcpy(bad, good, total);
      bad[pos] ^= mask;
      TEST_ASSERT_EQUAL(static_cast<int>(LoadStatus::BadCrc),
                        static_cast<int>(open_blob(bad, total).status));
    }
  }
}

static void test_open_detects_truncation_and_extension() {
  uint8_t buf[16];
  buf[0] = 1;
  buf[1] = 9;
  const size_t total = seal_blob(buf, 2, sizeof buf);
  buf[total] = 0;
  TEST_ASSERT_EQUAL(static_cast<int>(LoadStatus::BadCrc),
                    static_cast<int>(open_blob(buf, total + 1).status));
  TEST_ASSERT_EQUAL(static_cast<int>(LoadStatus::BadCrc),
                    static_cast<int>(open_blob(buf, total - 1).status));
}

void run_blob_tests() {
  RUN_TEST(test_crc32_check_value);
  RUN_TEST(test_crc32_empty_and_zero_bytes);
  RUN_TEST(test_seal_then_open_round_trip);
  RUN_TEST(test_seal_refuses_overflow);
  RUN_TEST(test_open_rejects_short_input);
  RUN_TEST(test_open_detects_flip_at_every_position);
  RUN_TEST(test_open_detects_truncation_and_extension);
}
