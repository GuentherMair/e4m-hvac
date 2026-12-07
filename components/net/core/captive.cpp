#include "e4m/net/captive.hpp"

#include <cstring>

namespace e4m::net {
namespace {

constexpr size_t kHeaderLen = 12;
constexpr size_t kMaxNameWire = 255;
constexpr uint32_t kTtlS = 30;
constexpr uint16_t kTypeA = 1;
constexpr uint16_t kClassIn = 1;

uint16_t be16(const uint8_t* p) {
  return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

// Returns the offset just past the question's QNAME, or 0 if it is not a
// plain, bounded, uncompressed name.
size_t skip_qname(const uint8_t* q, size_t len) {
  size_t pos = kHeaderLen;
  size_t wire = 0;
  for (;;) {
    if (pos >= len) return 0;
    const uint8_t l = q[pos];
    if (l == 0) return pos + 1;
    if (l & 0xC0) return 0;  // compression pointer or reserved type
    wire += 1u + l;
    if (wire + 1 > kMaxNameWire) return 0;
    pos += 1u + l;
  }
}

}  // namespace

size_t captive_dns_answer(const uint8_t* query, size_t len, uint8_t* out,
                          size_t out_cap) {
  if (query == nullptr || out == nullptr) return 0;
  if (len < kHeaderLen || len > kDnsMaxPacket) return 0;
  if (query[2] & 0x80) return 0;           // a response, not a query
  if ((query[2] & 0x78) != 0) return 0;    // opcode other than QUERY
  if (be16(query + 4) != 1) return 0;      // exactly one question
  if (be16(query + 6) != 0 || be16(query + 8) != 0) return 0;

  const size_t name_end = skip_qname(query, len);
  if (name_end == 0 || name_end + 4 > len) return 0;
  const uint16_t qtype = be16(query + name_end);
  const uint16_t qclass = be16(query + name_end + 2);
  if (qclass != kClassIn) return 0;

  const size_t question_end = name_end + 4;
  const bool answer_a = qtype == kTypeA;
  const size_t total = question_end + (answer_a ? 16 : 0);
  if (out_cap < total) return 0;

  out[0] = query[0];
  out[1] = query[1];
  out[2] = static_cast<uint8_t>(0x80 | 0x04 | (query[2] & 0x01));  // QR AA RD
  out[3] = 0x80;                                                   // RA
  out[4] = 0;
  out[5] = 1;
  out[6] = 0;
  out[7] = answer_a ? 1 : 0;
  std::memset(out + 8, 0, 4);
  std::memcpy(out + kHeaderLen, query + kHeaderLen, question_end - kHeaderLen);
  if (answer_a) {
    uint8_t* a = out + question_end;
    const uint8_t rr[12] = {0xC0, 0x0C, 0x00, kTypeA, 0x00, kClassIn,
                            static_cast<uint8_t>(kTtlS >> 24),
                            static_cast<uint8_t>(kTtlS >> 16),
                            static_cast<uint8_t>(kTtlS >> 8),
                            static_cast<uint8_t>(kTtlS), 0x00, 0x04};
    std::memcpy(a, rr, sizeof(rr));
    std::memcpy(a + sizeof(rr), kApIp4, sizeof(kApIp4));
  }
  return total;
}

bool is_captive_probe_path(std::string_view path) {
  const size_t q = path.find('?');
  if (q != std::string_view::npos) path = path.substr(0, q);
  static constexpr std::string_view kPaths[] = {
      "/generate_204",               // Android
      "/gen_204",                    // Android (older)
      "/hotspot-detect.html",        // Apple
      "/library/test/success.html",  // Apple (older)
      "/connecttest.txt",            // Windows
      "/ncsi.txt",                   // Windows (older)
      "/redirect",                   // Windows
      "/canonical.html",             // Firefox
      "/success.txt",                // Firefox
  };
  for (const auto p : kPaths) {
    if (path == p) return true;
  }
  return false;
}

}  // namespace e4m::net
