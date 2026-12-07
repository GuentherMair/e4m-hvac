#include <unity.h>

#include <cstdint>
#include <initializer_list>
#include <cstring>
#include <string>
#include <vector>

#include "e4m/ota/image_header.hpp"
#include "ota_test_util.hpp"

using e4m::ota::HeaderResult;
using e4m::ota::ImageHeaderCheck;
using e4m::ota::kHeaderBytesNeeded;
using otatest::kProject;
using otatest::make_image;

namespace {

// Feeds one byte at a time. Returns the number of bytes fed when the result
// first left NeedMore, or 0 if it never did; the final result in `out`.
size_t feed_bytewise(ImageHeaderCheck& c, const std::vector<uint8_t>& img,
                     HeaderResult& out) {
  size_t decided_at = 0;
  for (size_t i = 0; i < img.size(); ++i) {
    out = c.feed(&img[i], 1);
    if (out != HeaderResult::NeedMore && decided_at == 0) decided_at = i + 1;
  }
  return decided_at;
}

void set_chip(std::vector<uint8_t>& v, uint16_t chip) {
  v[otatest::kOffChip] = uint8_t(chip & 0xFF);
  v[otatest::kOffChip + 1] = uint8_t(chip >> 8);
}

void set_project(std::vector<uint8_t>& v, const char* name, size_t n) {
  std::memset(&v[otatest::kOffProject], 0, 32);
  std::memcpy(&v[otatest::kOffProject], name, n);
}

void test_valid_bytewise_needs_all_112_bytes() {
  const auto img = make_image();
  ImageHeaderCheck c(kProject);
  for (size_t i = 0; i < kHeaderBytesNeeded - 1; ++i) {
    TEST_ASSERT_EQUAL_INT(int(HeaderResult::NeedMore),
                          int(c.feed(&img[i], 1)));
  }
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok),
                        int(c.feed(&img[kHeaderBytesNeeded - 1], 1)));
  TEST_ASSERT_EQUAL_UINT32(kHeaderBytesNeeded, c.held());
  TEST_ASSERT_EQUAL_MEMORY(img.data(), c.bytes(), kHeaderBytesNeeded);
}

void test_valid_every_single_split_point() {
  const auto img = make_image();
  for (size_t k = 0; k <= img.size(); ++k) {
    ImageHeaderCheck c(kProject);
    const HeaderResult first = c.feed(img.data(), k);
    HeaderResult last = first;
    if (k < kHeaderBytesNeeded) {
      TEST_ASSERT_EQUAL_INT(int(HeaderResult::NeedMore), int(first));
      last = c.feed(img.data() + k, img.size() - k);
    } else {
      TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok), int(first));
    }
    TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok), int(last));
    TEST_ASSERT_EQUAL_UINT32(kHeaderBytesNeeded, c.held());
    TEST_ASSERT_EQUAL_MEMORY(img.data(), c.bytes(), kHeaderBytesNeeded);
  }
}

void test_valid_every_pair_of_split_points() {
  const auto img = make_image(256);
  for (size_t a = 0; a <= kHeaderBytesNeeded + 1; ++a) {
    for (size_t b = a; b <= kHeaderBytesNeeded + 1; ++b) {
      ImageHeaderCheck c(kProject);
      c.feed(img.data(), a);
      c.feed(img.data() + a, b - a);
      const HeaderResult r = c.feed(img.data() + b, img.size() - b);
      TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok), int(r));
      TEST_ASSERT_EQUAL_MEMORY(img.data(), c.bytes(), kHeaderBytesNeeded);
    }
  }
}

void test_truncated_prefix_never_decides() {
  const auto img = make_image();
  for (size_t n = 0; n < kHeaderBytesNeeded; ++n) {
    ImageHeaderCheck c(kProject);
    TEST_ASSERT_EQUAL_INT(int(HeaderResult::NeedMore),
                          int(c.feed(img.data(), n)));
    TEST_ASSERT_EQUAL_UINT32(n, c.held());
  }
}

void test_empty_feed_is_a_noop() {
  const auto img = make_image();
  ImageHeaderCheck c(kProject);
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::NeedMore), int(c.feed(nullptr, 0)));
  TEST_ASSERT_EQUAL_UINT32(0, c.held());
  c.feed(img.data(), 50);
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::NeedMore), int(c.feed(nullptr, 0)));
  TEST_ASSERT_EQUAL_UINT32(50, c.held());
}

void test_ok_is_sticky_and_ignores_the_rest() {
  const auto img = make_image();
  ImageHeaderCheck c(kProject);
  c.feed(img.data(), img.size());
  const std::vector<uint8_t> junk(500, 0x55);
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok),
                        int(c.feed(junk.data(), junk.size())));
  TEST_ASSERT_EQUAL_UINT32(kHeaderBytesNeeded, c.held());
  TEST_ASSERT_EQUAL_MEMORY(img.data(), c.bytes(), kHeaderBytesNeeded);
}

struct FailCase {
  const char* name;
  HeaderResult expect;
  size_t decided_at;  // bytes needed for the verdict
  void (*mutate)(std::vector<uint8_t>&);
};

void m_magic_00(std::vector<uint8_t>& v) { v[0] = 0x00; }
void m_magic_e8(std::vector<uint8_t>& v) { v[0] = 0xE8; }
void m_magic_ea(std::vector<uint8_t>& v) { v[0] = 0xEA; }
void m_magic_ff(std::vector<uint8_t>& v) { v[0] = 0xFF; }
void m_seg_0(std::vector<uint8_t>& v) { v[1] = 0; }
void m_seg_17(std::vector<uint8_t>& v) { v[1] = 17; }
void m_seg_255(std::vector<uint8_t>& v) { v[1] = 255; }
void m_chip_esp32(std::vector<uint8_t>& v) { set_chip(v, 0x0000); }
void m_chip_s2(std::vector<uint8_t>& v) { set_chip(v, 0x0002); }
void m_chip_c3(std::vector<uint8_t>& v) { set_chip(v, 0x0005); }
void m_chip_c2(std::vector<uint8_t>& v) { set_chip(v, 0x000C); }
void m_chip_c6(std::vector<uint8_t>& v) { set_chip(v, 0x000D); }
void m_chip_h2(std::vector<uint8_t>& v) { set_chip(v, 0x0010); }
void m_chip_hi_byte(std::vector<uint8_t>& v) { set_chip(v, 0x0109); }
void m_chip_swapped(std::vector<uint8_t>& v) { set_chip(v, 0x0900); }
void m_chip_ffff(std::vector<uint8_t>& v) { set_chip(v, 0xFFFF); }
void m_desc_first(std::vector<uint8_t>& v) { v[32] ^= 0x01; }
void m_desc_last(std::vector<uint8_t>& v) { v[35] ^= 0x80; }
void m_desc_zero(std::vector<uint8_t>& v) { std::memset(&v[32], 0, 4); }
void m_desc_swapped(std::vector<uint8_t>& v) {
  const uint8_t be[4] = {0xAB, 0xCD, 0x54, 0x32};
  std::memcpy(&v[32], be, 4);
}
void m_proj_other(std::vector<uint8_t>& v) { set_project(v, "other", 5); }
void m_proj_longer(std::vector<uint8_t>& v) { set_project(v, "e4m-hvac2", 9); }
void m_proj_prefix(std::vector<uint8_t>& v) { set_project(v, "e4m-hva", 7); }
void m_proj_case(std::vector<uint8_t>& v) { set_project(v, "E4M-HVAC", 8); }
void m_proj_empty(std::vector<uint8_t>& v) { set_project(v, "", 0); }

const FailCase kFailCases[] = {
    {"magic 00", HeaderResult::BadMagic, 1, m_magic_00},
    {"magic e8", HeaderResult::BadMagic, 1, m_magic_e8},
    {"magic ea", HeaderResult::BadMagic, 1, m_magic_ea},
    {"magic ff", HeaderResult::BadMagic, 1, m_magic_ff},
    {"segments 0", HeaderResult::BadMagic, 2, m_seg_0},
    {"segments 17", HeaderResult::BadMagic, 2, m_seg_17},
    {"segments 255", HeaderResult::BadMagic, 2, m_seg_255},
    {"chip esp32", HeaderResult::WrongChip, 14, m_chip_esp32},
    {"chip s2", HeaderResult::WrongChip, 14, m_chip_s2},
    {"chip c3", HeaderResult::WrongChip, 14, m_chip_c3},
    {"chip c2", HeaderResult::WrongChip, 14, m_chip_c2},
    {"chip c6", HeaderResult::WrongChip, 14, m_chip_c6},
    {"chip h2", HeaderResult::WrongChip, 14, m_chip_h2},
    {"chip hi byte", HeaderResult::WrongChip, 14, m_chip_hi_byte},
    {"chip byte swapped", HeaderResult::WrongChip, 14, m_chip_swapped},
    {"chip ffff", HeaderResult::WrongChip, 14, m_chip_ffff},
    {"desc first byte", HeaderResult::BadDescriptor, 36, m_desc_first},
    {"desc last byte", HeaderResult::BadDescriptor, 36, m_desc_last},
    {"desc zero", HeaderResult::BadDescriptor, 36, m_desc_zero},
    {"desc big endian", HeaderResult::BadDescriptor, 36, m_desc_swapped},
    {"project other", HeaderResult::WrongProject, 112, m_proj_other},
    {"project longer", HeaderResult::WrongProject, 112, m_proj_longer},
    {"project prefix", HeaderResult::WrongProject, 112, m_proj_prefix},
    {"project case", HeaderResult::WrongProject, 112, m_proj_case},
    {"project empty", HeaderResult::WrongProject, 112, m_proj_empty},
};

void test_failure_kinds_bytewise_at_exact_boundary() {
  for (const FailCase& fc : kFailCases) {
    auto img = make_image();
    fc.mutate(img);
    ImageHeaderCheck c(kProject);
    HeaderResult last = HeaderResult::NeedMore;
    const size_t at = feed_bytewise(c, img, last);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(fc.decided_at, at, fc.name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(int(fc.expect), int(last), fc.name);
    TEST_ASSERT_EQUAL_INT_MESSAGE(int(fc.expect), int(c.result()), fc.name);
  }
}

void test_failure_kinds_every_split_point() {
  for (const FailCase& fc : kFailCases) {
    auto img = make_image();
    fc.mutate(img);
    for (size_t k = 0; k <= img.size(); ++k) {
      ImageHeaderCheck c(kProject);
      c.feed(img.data(), k);
      const HeaderResult r = c.feed(img.data() + k, img.size() - k);
      TEST_ASSERT_EQUAL_INT_MESSAGE(int(fc.expect), int(r), fc.name);
    }
  }
}

void test_failure_is_sticky() {
  for (const FailCase& fc : kFailCases) {
    auto bad = make_image();
    fc.mutate(bad);
    ImageHeaderCheck c(kProject);
    c.feed(bad.data(), bad.size());
    const size_t held = c.held();
    const auto good = make_image();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        int(fc.expect), int(c.feed(good.data(), good.size())), fc.name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(held, c.held(), fc.name);
  }
}

void test_segment_count_bounds_are_accepted() {
  for (uint8_t n : {uint8_t(1), uint8_t(2), uint8_t(15), uint8_t(16)}) {
    auto img = make_image();
    img[1] = n;
    ImageHeaderCheck c(kProject);
    TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok),
                          int(c.feed(img.data(), img.size())));
  }
}

void test_earliest_defect_wins() {
  auto img = make_image();
  m_magic_ff(img);
  m_seg_0(img);
  m_chip_s2(img);
  m_desc_zero(img);
  m_proj_other(img);
  ImageHeaderCheck c(kProject);
  HeaderResult last{};
  TEST_ASSERT_EQUAL_UINT(1, feed_bytewise(c, img, last));
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::BadMagic), int(last));

  auto img2 = make_image();
  m_chip_s2(img2);
  m_desc_zero(img2);
  m_proj_other(img2);
  ImageHeaderCheck c2(kProject);
  TEST_ASSERT_EQUAL_UINT(14, feed_bytewise(c2, img2, last));
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::WrongChip), int(last));

  auto img3 = make_image();
  m_desc_zero(img3);
  m_proj_other(img3);
  ImageHeaderCheck c3(kProject);
  TEST_ASSERT_EQUAL_UINT(36, feed_bytewise(c3, img3, last));
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::BadDescriptor), int(last));
}

void test_project_name_is_nul_terminated_text() {
  // Bytes after the NUL are ignored.
  auto img = make_image();
  set_project(img, "e4m-hvac", 8);
  std::memcpy(&img[otatest::kOffProject + 9], "junk", 4);
  ImageHeaderCheck c(kProject);
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok),
                        int(c.feed(img.data(), img.size())));
}

void test_project_name_of_exactly_32_chars() {
  const std::string name32 = "0123456789abcdef0123456789abcdef";
  auto img = make_image();
  std::memcpy(&img[otatest::kOffProject], name32.data(), 32);

  ImageHeaderCheck same(name32);
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok),
                        int(same.feed(img.data(), img.size())));

  // Field has no terminator but the expected name is shorter.
  ImageHeaderCheck shorter(name32.substr(0, 31));
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::WrongProject),
                        int(shorter.feed(img.data(), img.size())));

  // Expected name too long to fit the 32 byte field never matches.
  ImageHeaderCheck longer(name32 + "x");
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::WrongProject),
                        int(longer.feed(img.data(), img.size())));
}

void test_empty_expected_name_matches_only_an_empty_field() {
  auto img = make_image();
  set_project(img, "", 0);
  ImageHeaderCheck empty_ok("");
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::Ok),
                        int(empty_ok.feed(img.data(), img.size())));

  const auto named = make_image();
  ImageHeaderCheck empty_bad("");
  TEST_ASSERT_EQUAL_INT(int(HeaderResult::WrongProject),
                        int(empty_bad.feed(named.data(), named.size())));
}

void test_hostile_uniform_buffers() {
  for (uint8_t fill : {uint8_t(0x00), uint8_t(0xFF), uint8_t(0xE9)}) {
    const std::vector<uint8_t> v(4096, fill);
    ImageHeaderCheck c(kProject);
    const HeaderResult r = c.feed(v.data(), v.size());
    TEST_ASSERT_TRUE(r != HeaderResult::Ok && r != HeaderResult::NeedMore);
  }
}

void test_random_streams_never_pass_or_crash() {
  uint32_t s = 0x12345678u;
  auto next = [&s]() {
    s = s * 1664525u + 1013904223u;
    return s >> 8;
  };
  for (int run = 0; run < 3000; ++run) {
    std::vector<uint8_t> v(1 + next() % 200);
    for (auto& b : v) b = uint8_t(next());
    if (run % 2 == 0) v[0] = 0xE9;  // reach the later checks too
    ImageHeaderCheck c(kProject);
    size_t at = 0;
    HeaderResult r = HeaderResult::NeedMore;
    while (at < v.size()) {
      const size_t n = 1 + next() % 40;
      const size_t take = n < v.size() - at ? n : v.size() - at;
      r = c.feed(v.data() + at, take);
      at += take;
    }
    TEST_ASSERT_TRUE(r != HeaderResult::Ok);
    TEST_ASSERT_TRUE(c.held() <= kHeaderBytesNeeded);
  }
}

}  // namespace

void run_header_check_tests() {
  RUN_TEST(test_valid_bytewise_needs_all_112_bytes);
  RUN_TEST(test_valid_every_single_split_point);
  RUN_TEST(test_valid_every_pair_of_split_points);
  RUN_TEST(test_truncated_prefix_never_decides);
  RUN_TEST(test_empty_feed_is_a_noop);
  RUN_TEST(test_ok_is_sticky_and_ignores_the_rest);
  RUN_TEST(test_failure_kinds_bytewise_at_exact_boundary);
  RUN_TEST(test_failure_kinds_every_split_point);
  RUN_TEST(test_failure_is_sticky);
  RUN_TEST(test_segment_count_bounds_are_accepted);
  RUN_TEST(test_earliest_defect_wins);
  RUN_TEST(test_project_name_is_nul_terminated_text);
  RUN_TEST(test_project_name_of_exactly_32_chars);
  RUN_TEST(test_empty_expected_name_matches_only_an_empty_field);
  RUN_TEST(test_hostile_uniform_buffers);
  RUN_TEST(test_random_streams_never_pass_or_crash);
}
