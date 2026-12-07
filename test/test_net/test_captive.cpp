#include <unity.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "e4m/net/captive.hpp"
#include "e4m/types.hpp"
#include "net_fake_random.hpp"
#include "suites.hpp"

using namespace e4m::net;
using Bytes = std::vector<uint8_t>;

namespace {

Bytes make_query(const std::vector<std::string>& labels, uint16_t qtype,
                 uint16_t qclass = 1, uint16_t id = 0x1234,
                 uint16_t flags = 0x0100, uint16_t qdcount = 1) {
  Bytes q = {static_cast<uint8_t>(id >> 8),     static_cast<uint8_t>(id),
             static_cast<uint8_t>(flags >> 8),  static_cast<uint8_t>(flags),
             static_cast<uint8_t>(qdcount >> 8), static_cast<uint8_t>(qdcount),
             0, 0, 0, 0, 0, 0};
  for (const auto& l : labels) {
    q.push_back(static_cast<uint8_t>(l.size()));
    q.insert(q.end(), l.begin(), l.end());
  }
  q.push_back(0);
  q.push_back(static_cast<uint8_t>(qtype >> 8));
  q.push_back(static_cast<uint8_t>(qtype));
  q.push_back(static_cast<uint8_t>(qclass >> 8));
  q.push_back(static_cast<uint8_t>(qclass));
  return q;
}

// Exact-size buffers so AddressSanitizer sees any out-of-bounds access.
Bytes answer(const Bytes& q, size_t out_cap = 512) {
  Bytes in(q);
  std::vector<uint8_t> out(out_cap);
  const size_t n = captive_dns_answer(in.data(), in.size(), out.data(), out.size());
  TEST_ASSERT_TRUE(n <= out_cap);
  out.resize(n);
  return out;
}

void expect_bytes(const Bytes& expected, const Bytes& actual) {
  TEST_ASSERT_EQUAL_UINT32(expected.size(), actual.size());
  if (!expected.empty())
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), actual.data(), expected.size());
}

void test_golden_a_query_example_com() {
  const Bytes q = {0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
                   0x00, 0x00, 0x07, 'e',  'x',  'a',  'm',  'p',  'l',  'e',
                   0x03, 'c',  'o',  'm',  0x00, 0x00, 0x01, 0x00, 0x01};
  const Bytes expected = {
      0x12, 0x34, 0x85, 0x80, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
      0x07, 'e',  'x',  'a',  'm',  'p',  'l',  'e',  0x03, 'c',  'o',  'm',
      0x00, 0x00, 0x01, 0x00, 0x01,
      0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x1E, 0x00, 0x04,
      192,  168,  4,    1};
  expect_bytes(expected, answer(q));
}

void test_a_query_mixed_case_name_is_echoed_verbatim() {
  const Bytes q = make_query({"ExAmPlE", "CoM"}, 1);
  const Bytes r = answer(q);
  TEST_ASSERT_TRUE(r.size() > q.size());
  TEST_ASSERT_EQUAL_UINT8_ARRAY(q.data() + 12, r.data() + 12, q.size() - 12);
}

void test_rd_flag_copied_and_id_preserved() {
  Bytes r = answer(make_query({"a"}, 1, 1, 0xBEEF, 0x0000));
  TEST_ASSERT_EQUAL_HEX8(0xBE, r[0]);
  TEST_ASSERT_EQUAL_HEX8(0xEF, r[1]);
  TEST_ASSERT_EQUAL_HEX8(0x84, r[2]);  // QR + AA, no RD
  TEST_ASSERT_EQUAL_HEX8(0x80, r[3]);  // RA, rcode 0
  r = answer(make_query({"a"}, 1, 1, 0xBEEF, 0x0100));
  TEST_ASSERT_EQUAL_HEX8(0x85, r[2]);  // + RD
}

void test_root_name_query_answered() {
  TEST_ASSERT_TRUE(answer(make_query({}, 1)).size() > 12);
}

void test_non_a_types_get_empty_noerror() {
  for (uint16_t t : {28, 65, 16, 15, 2, 255, 12}) {
    const Bytes r = answer(make_query({"example", "com"}, t));
    TEST_ASSERT_TRUE(r.size() >= 12);
    TEST_ASSERT_EQUAL_HEX8(0x80, r[3]);                       // rcode 0
    TEST_ASSERT_EQUAL_HEX8(0, r[6]);                          // ancount
    TEST_ASSERT_EQUAL_HEX8(0, r[7]);
    TEST_ASSERT_EQUAL_UINT32(make_query({"example", "com"}, t).size(), r.size());
  }
}

void test_non_in_class_not_answered() {
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({"a"}, 1, 3)).size());
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({"a"}, 1, 255)).size());
}

void test_responses_and_wrong_opcodes_and_counts_ignored() {
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({"a"}, 1, 1, 1, 0x8100)).size());  // QR=1
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({"a"}, 1, 1, 1, 0x0900)).size());  // opcode 1
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({"a"}, 1, 1, 1, 0x2800)).size());  // opcode 5
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({"a"}, 1, 1, 1, 0x0100, 0)).size());
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({"a"}, 1, 1, 1, 0x0100, 2)).size());
  Bytes q = make_query({"a"}, 1);
  q[7] = 1;  // ancount != 0 in a query
  TEST_ASSERT_EQUAL_UINT32(0, answer(q).size());
}

void test_edns_additional_record_tolerated_not_echoed() {
  Bytes q = make_query({"a", "b"}, 1);
  q[11] = 1;  // arcount
  const Bytes opt = {0x00, 0x00, 0x29, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  q.insert(q.end(), opt.begin(), opt.end());
  const Bytes r = answer(q);
  TEST_ASSERT_TRUE(r.size() > 12);
  TEST_ASSERT_EQUAL_HEX8(0, r[10]);
  TEST_ASSERT_EQUAL_HEX8(0, r[11]);
  TEST_ASSERT_EQUAL_HEX8(1, r[7]);
}

void test_label_and_name_length_limits() {
  const std::string l63(63, 'a');
  const std::string l64(64, 'a');
  TEST_ASSERT_TRUE(answer(make_query({l63}, 1)).size() > 12);
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({l64}, 1)).size());
  // 4 labels of 63 = 4*64 + 1 = 257 > 255 octets on the wire.
  TEST_ASSERT_EQUAL_UINT32(0, answer(make_query({l63, l63, l63, l63}, 1)).size());
  // 3 labels of 63 + 1 of 61: 3*64 + 62 + 1 = 255.
  TEST_ASSERT_TRUE(answer(make_query({l63, l63, l63, std::string(61, 'b')}, 1)).size() > 12);
  TEST_ASSERT_EQUAL_UINT32(
      0, answer(make_query({l63, l63, l63, std::string(62, 'b')}, 1)).size());
}

void test_compression_and_reserved_label_types_rejected() {
  Bytes q = make_query({"a"}, 1);
  q[12] = 0xC0;  // pointer where a label length is expected
  q[13] = 0x0C;
  TEST_ASSERT_EQUAL_UINT32(0, answer(q).size());
  q = make_query({"a"}, 1);
  q[12] = 0x80;
  TEST_ASSERT_EQUAL_UINT32(0, answer(q).size());
  q[12] = 0x40;
  TEST_ASSERT_EQUAL_UINT32(0, answer(q).size());
  // Self-referencing pointer loop.
  const Bytes loop = {0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xC0, 0x0C, 0, 1, 0, 1};
  TEST_ASSERT_EQUAL_UINT32(0, answer(loop).size());
}

void test_truncated_queries_never_answered_or_crash() {
  const Bytes q = make_query({"example", "com"}, 1);
  for (size_t n = 0; n < q.size(); ++n) {
    Bytes cut(q.begin(), q.begin() + static_cast<long>(n));
    TEST_ASSERT_EQUAL_UINT32(0, answer(cut).size());
  }
  TEST_ASSERT_TRUE(answer(q).size() > 0);
}

void test_oversized_packet_rejected() {
  Bytes q = make_query({"a"}, 1);
  q.resize(kDnsMaxPacket + 1, 0);
  TEST_ASSERT_EQUAL_UINT32(0, answer(q).size());
  q.resize(kDnsMaxPacket);
  TEST_ASSERT_TRUE(answer(q).size() > 0);  // trailing padding tolerated
  q.resize(100000, 0xFF);
  TEST_ASSERT_EQUAL_UINT32(0, answer(q).size());
}

void test_small_output_buffer_yields_empty() {
  const Bytes q = make_query({"example", "com"}, 1);
  const size_t need = answer(q).size();
  for (size_t cap = 0; cap < need; ++cap)
    TEST_ASSERT_EQUAL_UINT32(0, answer(q, cap).size());
  TEST_ASSERT_EQUAL_UINT32(need, answer(q, need).size());
  uint8_t dummy = 0;
  TEST_ASSERT_EQUAL_UINT32(0, captive_dns_answer(nullptr, 0, &dummy, 1));
  TEST_ASSERT_EQUAL_UINT32(0, captive_dns_answer(q.data(), q.size(), nullptr, 100));
}

bool well_formed_response(const Bytes& r, const Bytes& q) {
  if (r.size() < 12 || r.size() > 512) return false;
  if (r[0] != q[0] || r[1] != q[1]) return false;
  if (!(r[2] & 0x80)) return false;                      // QR
  if ((r[2] & 0x78) != 0) return false;                  // opcode
  if (r[4] != 0 || r[5] != 1) return false;              // qdcount
  if (r[8] || r[9] || r[10] || r[11]) return false;      // ns/ar
  const bool has_answer = r[7] == 1;
  if (has_answer) {
    if (r.size() < 16) return false;
    const size_t tail = r.size() - 16;
    if (std::memcmp(&r[r.size() - 4], "\xC0\xA8\x04\x01", 4) != 0) return false;
    if (r[tail] != 0xC0 || r[tail + 1] != 0x0C) return false;
  }
  return true;
}

void test_fuzz_random_and_mutated_packets() {
  e4m::fakes::NetXorShift rng(0xC0FFEE);
  const Bytes base = make_query({"connectivitycheck", "gstatic", "com"}, 1);
  size_t answered = 0;
  for (int iter = 0; iter < 20000; ++iter) {
    Bytes q;
    const uint32_t mode = rng.below(4);
    if (mode == 0) {  // pure noise
      q.resize(rng.below(600));
      for (auto& b : q) b = static_cast<uint8_t>(rng.next());
    } else if (mode == 1) {  // mutated valid query
      q = base;
      const uint32_t flips = 1 + rng.below(4);
      for (uint32_t i = 0; i < flips; ++i)
        q[rng.below(static_cast<uint32_t>(q.size()))] = static_cast<uint8_t>(rng.next());
    } else if (mode == 2) {  // truncated mutated
      q = base;
      q[rng.below(static_cast<uint32_t>(q.size()))] = static_cast<uint8_t>(rng.next());
      q.resize(rng.below(static_cast<uint32_t>(q.size()) + 1));
    } else {  // valid header, random body
      q.assign(12, 0);
      q[0] = 1;
      q[5] = 1;
      q[2] = 0x01;
      const uint32_t n = rng.below(300);
      for (uint32_t i = 0; i < n; ++i) q.push_back(static_cast<uint8_t>(rng.next()));
    }
    const size_t cap = rng.below(3) == 0 ? rng.below(64) : 512;
    std::vector<uint8_t> in(q);
    std::vector<uint8_t> out(cap);
    const size_t n = captive_dns_answer(in.data(), in.size(), out.data(), out.size());
    TEST_ASSERT_TRUE(n <= cap);
    if (n > 0) {
      ++answered;
      out.resize(n);
      TEST_ASSERT_TRUE(well_formed_response(out, q));
    }
  }
  TEST_ASSERT_TRUE(answered > 100);  // the fuzzer reached the success path
}

struct PathCase {
  const char* path;
  bool probe;
};

void test_probe_path_table() {
  const PathCase table[] = {
      {"/generate_204", true},
      {"/gen_204", true},
      {"/hotspot-detect.html", true},
      {"/library/test/success.html", true},
      {"/connecttest.txt", true},
      {"/ncsi.txt", true},
      {"/redirect", true},
      {"/canonical.html", true},
      {"/success.txt", true},
      {"/generate_204?x=1", true},
      {"/hotspot-detect.html?a=b&c", true},
      {"/", false},
      {"", false},
      {"/index.html", false},
      {"/api/state", false},
      {"/generate_204/", false},
      {"/generate_2040", false},
      {"/generate_20", false},
      {"/GENERATE_204", false},
      {"generate_204", false},
      {"/x/generate_204", false},
      {"/redirect/evil", false},
      {"/library/test/success.htm", false},
      {"//generate_204", false},
      {"/success.txt%00", false},
      {"/?/generate_204", false},
  };
  for (const auto& c : table)
    TEST_ASSERT_EQUAL_MESSAGE(c.probe, is_captive_probe_path(c.path), c.path);
  const std::string with_nul("/gen_204\0x", 10);
  TEST_ASSERT_FALSE(is_captive_probe_path(with_nul));
}

}  // namespace

void run_captive_tests() {
  RUN_TEST(test_golden_a_query_example_com);
  RUN_TEST(test_a_query_mixed_case_name_is_echoed_verbatim);
  RUN_TEST(test_rd_flag_copied_and_id_preserved);
  RUN_TEST(test_root_name_query_answered);
  RUN_TEST(test_non_a_types_get_empty_noerror);
  RUN_TEST(test_non_in_class_not_answered);
  RUN_TEST(test_responses_and_wrong_opcodes_and_counts_ignored);
  RUN_TEST(test_edns_additional_record_tolerated_not_echoed);
  RUN_TEST(test_label_and_name_length_limits);
  RUN_TEST(test_compression_and_reserved_label_types_rejected);
  RUN_TEST(test_truncated_queries_never_answered_or_crash);
  RUN_TEST(test_oversized_packet_rejected);
  RUN_TEST(test_small_output_buffer_yields_empty);
  RUN_TEST(test_fuzz_random_and_mutated_packets);
  RUN_TEST(test_probe_path_table);
}
