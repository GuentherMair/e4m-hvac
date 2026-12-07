#include <unity.h>

#include <cstring>
#include <vector>

#include "e4m/cn105/decoder.hpp"
#include "e4m/cn105/frame.hpp"
#include "helpers.hpp"
#include "suites.hpp"
#include "vectors.hpp"

using namespace e4m::cn105;
namespace v = cn105_vec;

namespace {

using Bytes = std::vector<uint8_t>;
using Frames = std::vector<Frame>;

struct Rng {
  uint32_t s;
  uint32_t next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  uint32_t below(uint32_t n) { return next() % n; }
};

void append(Bytes& s, const uint8_t* p, size_t n) {
  s.insert(s.end(), p, p + n);
}

void append_vec(Bytes& s, const v::Vec& vec) { append(s, vec.bytes, vec.len); }

Bytes vec_bytes(const v::Vec& vec) {
  return Bytes(vec.bytes, vec.bytes + vec.len);
}

Frame frame_from(const Bytes& s, size_t start, size_t n) {
  Frame f;
  f.type = s[start + 1];
  f.len = static_cast<uint8_t>(n);
  for (size_t i = 0; i < n; ++i) f.payload[i] = s[start + 5 + i];
  return f;
}

bool valid_frame_at(const Bytes& s, size_t st, size_t e) {
  if (s[st] != kStart || e < st + 5) return false;
  if (s[st + 2] != kFixed2 || s[st + 3] != kFixed3) return false;
  const size_t n = s[st + 4];
  if (n > kMaxPayload || st + 5 + n != e) return false;
  return checksum(&s[st], 5 + n) == s[e];
}

// Independent model of the framing rule: the frame that completes first
// wins (earliest start on a tie); everything up to its end is consumed.
Frames reference_decode(const Bytes& s) {
  Frames out;
  size_t consumed = 0;
  for (size_t e = 0; e < s.size(); ++e) {
    const size_t lowest = e + 1 > kMaxFrameLen ? e + 1 - kMaxFrameLen : 0;
    for (size_t st = consumed > lowest ? consumed : lowest; st <= e; ++st) {
      if (!valid_frame_at(s, st, e)) continue;
      out.push_back(frame_from(s, st, s[st + 4]));
      consumed = e + 1;
      break;
    }
  }
  return out;
}

Frames run_decoder(const Bytes& s, DecoderCounters* counters = nullptr) {
  Decoder d;
  Frames out;
  bool invariants = true;
  for (uint8_t b : s) {
    auto f = d.feed(b);
    invariants = invariants && d.buffered() < kMaxFrameLen;
    if (f) {
      out.push_back(*f);
      invariants = invariants && d.buffered() == 0;  // one frame per byte
    }
  }
  TEST_ASSERT_TRUE_MESSAGE(invariants, "decoder buffer invariant");
  if (counters) *counters = d.counters();
  return out;
}

void expect_same(const Frames& want, const Frames& got) {
  TEST_ASSERT_EQUAL_UINT(want.size(), got.size());
  for (size_t i = 0; i < want.size() && i < got.size(); ++i) {
    TEST_ASSERT_TRUE_MESSAGE(same_frame(want[i], got[i]), "frame differs");
  }
}

Frame clean_frame(const v::Vec& vec) { return frame_of(vec.bytes, vec.len); }

Frame random_frame(Rng& r, size_t n) {
  static const uint8_t types[] = {0x5A, 0x7A, 0x41, 0x61, 0x42, 0x62};
  Frame f;
  f.type = types[r.below(6)];
  f.len = static_cast<uint8_t>(n);
  for (size_t i = 0; i < n; ++i) {
    f.payload[i] = static_cast<uint8_t>(r.below(0xF1));
  }
  return f;
}

// Wire image whose checksum byte is not the start byte (f is adjusted).
Bytes wire_of(Frame& f) {
  for (;;) {
    WireBytes w = serialize(f);
    if (w.data[w.len - 1] != kStart) {
      return Bytes(w.data.data(), w.data.data() + w.len);
    }
    if (f.len > 0) {
      ++f.payload[f.len - 1];
    } else {
      ++f.type;
    }
  }
}

// What a decoder starting fresh at `st` would accept without any resync.
bool false_accept_at(const Bytes& s, size_t st) {
  if (st + 4 >= s.size() || s[st + 2] != kFixed2 || s[st + 3] != kFixed3) {
    return false;
  }
  const size_t n = s[st + 4];
  if (n > kMaxPayload || st + 5 + n >= s.size()) return false;
  return checksum(&s[st], 5 + n) == s[st + 5 + n];
}

}  // namespace

void test_all_vectors_back_to_back() {
  Bytes s;
  for (size_t i = 0; i < v::kAllCount; ++i) append_vec(s, v::kAll[i]);
  DecoderCounters c;
  Frames got = run_decoder(s, &c);
  TEST_ASSERT_EQUAL_UINT(v::kAllCount, got.size());
  for (size_t i = 0; i < v::kAllCount; ++i) {
    TEST_ASSERT_TRUE(same_frame(clean_frame(v::kAll[i]), got[i]));
  }
  TEST_ASSERT_EQUAL_UINT32(v::kAllCount, c.frames);
  TEST_ASSERT_EQUAL_UINT32(0, c.bad_checksum + c.bad_header + c.oversize);
  TEST_ASSERT_EQUAL_UINT32(0, c.resyncs + c.skipped_bytes);
}

void test_identical_frames_back_to_back() {
  Bytes s;
  for (int i = 0; i < 50; ++i) append_vec(s, v::kAll[0]);
  TEST_ASSERT_EQUAL_UINT(50, run_decoder(s).size());
}

// Delivery granularity changes nothing: same frames, same counters.
void test_random_chunking_equals_byte_at_a_time() {
  Rng r{0x1234ABCDu};
  Bytes s;
  for (int round = 0; round < 40; ++round) {
    for (size_t i = 0; i < v::kAllCount; ++i) {
      append_vec(s, v::kAll[i]);
      if (r.below(3) == 0) s.push_back(static_cast<uint8_t>(r.below(0xF0)));
    }
  }
  DecoderCounters one;
  Frames want = run_decoder(s, &one);
  TEST_ASSERT_EQUAL_UINT(40 * v::kAllCount, want.size());
  for (int trial = 0; trial < 30; ++trial) {
    Decoder d;
    Frames got;
    size_t pos = 0;
    while (pos < s.size()) {
      size_t n = 1 + r.below(50);
      if (n > s.size() - pos) n = s.size() - pos;
      d.feed(s.data() + pos, n, [&](const Frame& f) { got.push_back(f); });
      pos += n;
    }
    expect_same(want, got);
    TEST_ASSERT_EQUAL_UINT32(one.frames, d.counters().frames);
    TEST_ASSERT_EQUAL_UINT32(one.bad_checksum, d.counters().bad_checksum);
    TEST_ASSERT_EQUAL_UINT32(one.skipped_bytes, d.counters().skipped_bytes);
  }
}

// Any single-byte change breaks the checksum; the next frame still arrives.
void test_corruption_every_byte_every_value() {
  const v::Vec& tail = v::kAll[11];  // R2
  for (size_t k = 0; k < v::kAllCount; ++k) {
    const v::Vec& vec = v::kAll[k];
    for (size_t pos = 0; pos < vec.len; ++pos) {
      for (unsigned x = 1; x < 256; ++x) {
        Bytes s = vec_bytes(vec);
        s[pos] ^= static_cast<uint8_t>(x);
        append_vec(s, vec);
        append_vec(s, tail);
        Frames got = run_decoder(s);
        if (pos != 4) {
          // N is intact, so the damaged frame cannot complete validly.
          TEST_ASSERT_EQUAL_UINT_MESSAGE(2, got.size(), vec.name);
          TEST_ASSERT_TRUE(same_frame(clean_frame(vec), got[0]));
          TEST_ASSERT_TRUE(same_frame(clean_frame(tail), got[1]));
        } else {
          expect_same(reference_decode(s), got);
        }
      }
    }
  }
}

// Every prefix of every vector, followed by clean traffic.
void test_truncation_at_every_length() {
  for (size_t k = 0; k < v::kAllCount; ++k) {
    const v::Vec& vec = v::kAll[k];
    for (size_t cut = 0; cut < vec.len; ++cut) {
      Bytes s(vec.bytes, vec.bytes + cut);
      append_vec(s, vec);
      append_vec(s, vec);
      Frames got = run_decoder(s);
      expect_same(reference_decode(s), got);
      TEST_ASSERT_TRUE(got.size() >= 1);
      // The last frame always arrives: nothing can span a whole frame.
      TEST_ASSERT_TRUE(same_frame(clean_frame(vec), got.back()));
    }
  }
}

void test_truncated_frame_alone_delivers_nothing() {
  for (size_t k = 0; k < v::kAllCount; ++k) {
    const v::Vec& vec = v::kAll[k];
    for (size_t cut = 0; cut < vec.len; ++cut) {
      Decoder d;
      for (size_t i = 0; i < cut; ++i) TEST_ASSERT_FALSE(d.feed(vec.bytes[i]));
      TEST_ASSERT_EQUAL_UINT(cut, d.buffered());
      d.reset();
      TEST_ASSERT_EQUAL_UINT(0, d.buffered());
      auto got = decode_all(d, vec.bytes, vec.len);
      TEST_ASSERT_EQUAL_UINT(1, got.size());
    }
  }
}

// A long truncated candidate must not hold back a short valid frame.
void test_open_candidate_does_not_delay_next_frame() {
  const uint8_t head[] = {0xFC, 0x62, 0x01, 0x30, 0x20, 0x11, 0x22, 0x33};
  Decoder d;
  for (uint8_t b : head) TEST_ASSERT_FALSE(d.feed(b));
  const v::Vec& r1 = v::kAll[10];
  for (size_t i = 0; i + 1 < r1.len; ++i) {
    TEST_ASSERT_FALSE(d.feed(r1.bytes[i]));
  }
  auto f = d.feed(r1.bytes[r1.len - 1]);
  TEST_ASSERT_TRUE(f.has_value());
  TEST_ASSERT_TRUE(same_frame(clean_frame(r1), *f));
  TEST_ASSERT_EQUAL_UINT(0, d.buffered());
  TEST_ASSERT_EQUAL_UINT32(1, d.counters().resyncs);
}

void test_oversize_boundaries() {
  for (unsigned n = 0; n <= 255; ++n) {
    Bytes s = {0xFC, 0x62, 0x01, 0x30, static_cast<uint8_t>(n)};
    for (unsigned i = 0; i < n; ++i) s.push_back(static_cast<uint8_t>(i));
    s.push_back(checksum(s.data(), s.size()));
    DecoderCounters c;
    Frames got = run_decoder(s, &c);
    if (n <= kMaxPayload) {
      TEST_ASSERT_EQUAL_UINT(1, got.size());
      TEST_ASSERT_EQUAL_UINT8(n, got[0].len);
      TEST_ASSERT_EQUAL_UINT32(0, c.oversize);
    } else {
      // N was never trusted: no frame, however consistent the checksum.
      TEST_ASSERT_EQUAL_UINT(0, got.size());
      TEST_ASSERT_EQUAL_UINT32(1, c.oversize);
    }
  }
}

// Rejected at the length byte; the bytes behind it are not swallowed.
void test_oversize_then_valid_frame() {
  const v::Vec& r2 = v::kAll[11];
  for (unsigned n : {33u, 34u, 100u, 254u, 255u}) {
    Bytes s = {0xFC, 0x62, 0x01, 0x30, static_cast<uint8_t>(n)};
    append_vec(s, r2);
    DecoderCounters c;
    Frames got = run_decoder(s, &c);
    TEST_ASSERT_EQUAL_UINT(1, got.size());
    TEST_ASSERT_TRUE(same_frame(clean_frame(r2), got[0]));
    TEST_ASSERT_EQUAL_UINT32(1, c.oversize);
  }
  Decoder d;
  const uint8_t head[] = {0xFC, 0x62, 0x01, 0x30, 0xFF};
  for (uint8_t b : head) d.feed(b);
  TEST_ASSERT_EQUAL_UINT(0, d.buffered());
}

void test_maximum_size_frames() {
  for (uint8_t t : {type::kConnectReply, type::kSetReply, type::kInfoReply}) {
    Rng r{77};
    for (size_t n = 0; n <= kMaxPayload; ++n) {
      Frame f = random_frame(r, n);
      f.type = t;
      Bytes s = wire_of(f);
      TEST_ASSERT_EQUAL_UINT(n + 6, s.size());
      Frames got = run_decoder(s);
      TEST_ASSERT_EQUAL_UINT(1, got.size());
      TEST_ASSERT_TRUE(same_frame(f, got[0]));
    }
  }
}

// Start bytes inside the payload are just data.
void test_payload_full_of_start_bytes() {
  Frame f;
  f.type = type::kInfoReply;
  f.len = kMaxPayload;
  for (auto& b : f.payload) b = kStart;
  WireBytes w = serialize(f);
  auto got = decode_all(w.data.data(), w.len);
  TEST_ASSERT_EQUAL_UINT(1, got.size());
  TEST_ASSERT_TRUE(same_frame(f, got[0]));
}

void test_bad_header_every_value() {
  const v::Vec& r2 = v::kAll[11];
  for (int which = 0; which < 2; ++which) {
    for (unsigned x = 0; x < 256; ++x) {
      const uint8_t good = which == 0 ? kFixed2 : kFixed3;
      if (x == good) continue;
      Bytes s = vec_bytes(r2);
      s[2 + which] = static_cast<uint8_t>(x);
      s[21] = checksum(s.data(), 21);  // consistent, header still wrong
      append_vec(s, r2);
      DecoderCounters c;
      Frames got = run_decoder(s, &c);
      TEST_ASSERT_EQUAL_UINT(1, got.size());
      TEST_ASSERT_TRUE(same_frame(clean_frame(r2), got[0]));
      // Each extra start byte in the damaged frame opens one more candidate.
      uint32_t starts = 0;
      for (size_t i = 1; i < r2.len; ++i) starts += s[i] == kStart;
      TEST_ASSERT_EQUAL_UINT32(1 + starts, c.bad_header);
    }
  }
}

void test_resync_after_stray_start_bytes() {
  const v::Vec& r4 = v::kAll[13];
  for (int strays = 1; strays <= 5; ++strays) {
    Bytes s(static_cast<size_t>(strays), kStart);
    append_vec(s, r4);
    Frames got = run_decoder(s);
    TEST_ASSERT_EQUAL_UINT(1, got.size());
    TEST_ASSERT_TRUE(same_frame(clean_frame(r4), got[0]));
  }
  // A start byte plus a valid-looking prefix in front of the real frame.
  Bytes s = {0xFC, 0x62, 0x01, 0x30, 0x10, 0x03};
  append_vec(s, r4);
  Frames got = run_decoder(s);
  TEST_ASSERT_EQUAL_UINT(1, got.size());
  TEST_ASSERT_TRUE(same_frame(clean_frame(r4), got[0]));
}

void test_counters_per_failure_kind() {
  const v::Vec& r2 = v::kAll[11];
  Decoder d;
  Bytes bad = vec_bytes(r2);
  bad[21] ^= 0x55;
  decode_all(d, bad.data(), bad.size());
  TEST_ASSERT_EQUAL_UINT32(1, d.counters().bad_checksum);
  TEST_ASSERT_EQUAL_UINT32(0, d.counters().bad_header);
  const uint8_t hdr[] = {0xFC, 0x62, 0x02, 0x30, 0x10};
  decode_all(d, hdr, sizeof(hdr));
  TEST_ASSERT_EQUAL_UINT32(1, d.counters().bad_header);
  const uint8_t big[] = {0xFC, 0x62, 0x01, 0x30, 0x21};
  decode_all(d, big, sizeof(big));
  TEST_ASSERT_EQUAL_UINT32(1, d.counters().oversize);
  const uint8_t noise[] = {0x00, 0x11, 0x22};
  decode_all(d, noise, sizeof(noise));
  auto ok = decode_all(d, r2.bytes, r2.len);
  TEST_ASSERT_EQUAL_UINT(1, ok.size());
  const DecoderCounters& c = d.counters();
  TEST_ASSERT_EQUAL_UINT32(1, c.frames);
  TEST_ASSERT_EQUAL_UINT32(3, c.resyncs);
  TEST_ASSERT_TRUE(c.skipped_bytes >= sizeof(noise));
}

// 10 000 garbage segments, each followed by a valid frame.
void test_fuzz_garbage_interleaved_with_valid_frames() {
  Rng r{0xC0FFEE11u};
  Bytes s;
  Frames expected;
  std::vector<bool> garbage;
  auto push_garbage = [&](uint8_t b) {
    s.push_back(b);
    garbage.push_back(true);
  };
  auto noise = [&]() { return static_cast<uint8_t>(r.below(0xF1)); };

  for (int i = 0; i < 10000; ++i) {
    switch (r.below(6)) {
      case 0:  // noise
        for (uint32_t k = 1 + r.below(24); k > 0; --k) push_garbage(noise());
        break;
      case 1:
      case 2: {  // header-valid, wrong checksum, maybe truncated
        const size_t n = r.below(kMaxPayload + 1);
        const size_t start = s.size();
        for (uint8_t b : {kStart, noise(), kFixed2, kFixed3,
                          static_cast<uint8_t>(n)}) {
          push_garbage(b);
        }
        for (size_t k = 0; k < n; ++k) push_garbage(noise());
        uint8_t bad;
        do {
          bad = static_cast<uint8_t>(checksum(&s[start], 5 + n) ^
                                     (1 + r.below(255)));
        } while (bad == kStart);
        push_garbage(bad);
        if (r.below(2) == 0) {
          const size_t keep = 1 + r.below(5 + n);
          s.resize(start + keep);
          garbage.resize(start + keep);
        }
        break;
      }
      case 3: {  // wrong offset 2 or 3
        uint8_t a = kFixed2, b = kFixed3;
        (r.below(2) ? a : b) ^= static_cast<uint8_t>(1 + r.below(255));
        for (uint8_t x : {kStart, noise(), a, b}) push_garbage(x);
        for (uint32_t k = r.below(10); k > 0; --k) push_garbage(noise());
        break;
      }
      case 4:  // oversize
        for (uint8_t x : {kStart, noise(), kFixed2, kFixed3,
                          static_cast<uint8_t>(33 + r.below(223))}) {
          push_garbage(x);
        }
        for (uint32_t k = r.below(10); k > 0; --k) push_garbage(noise());
        break;
      default:  // stray start bytes
        for (uint32_t k = 1 + r.below(3); k > 0; --k) push_garbage(kStart);
        break;
    }
    Frame f = random_frame(r, r.below(kMaxPayload + 1));
    Bytes w = wire_of(f);
    append(s, w.data(), w.size());
    garbage.insert(garbage.end(), w.size(), false);
    expected.push_back(f);
  }

  // The checksum is only 8 bits wide: make sure no garbage candidate can
  // accidentally validate (flip a garbage byte inside its own window).
  for (int pass = 0; pass < 100; ++pass) {
    bool changed = false;
    for (size_t st = 0; st < s.size(); ++st) {
      if (!garbage[st] || s[st] != kStart || !false_accept_at(s, st)) continue;
      TEST_ASSERT_TRUE(st + 1 < s.size() && garbage[st + 1]);
      s[st + 1] ^= 0x02;
      changed = true;
    }
    if (!changed) break;
    TEST_ASSERT_TRUE(pass < 99);
  }

  DecoderCounters c;
  Frames got = run_decoder(s, &c);
  expect_same(expected, got);
  expect_same(reference_decode(s), got);
  TEST_ASSERT_EQUAL_UINT32(10000, c.frames);
  TEST_ASSERT_TRUE(c.bad_checksum > 0);
  TEST_ASSERT_TRUE(c.bad_header > 0);
  TEST_ASSERT_TRUE(c.oversize > 0);
  TEST_ASSERT_TRUE(c.resyncs >= c.bad_checksum + c.bad_header + c.oversize);
  TEST_ASSERT_TRUE(c.skipped_bytes > 0);

  // Random chunk delivery of the same stream gives the same result.
  Decoder d;
  Frames chunked;
  size_t pos = 0;
  while (pos < s.size()) {
    size_t n = 1 + r.below(64);
    if (n > s.size() - pos) n = s.size() - pos;
    d.feed(s.data() + pos, n, [&](const Frame& f) { chunked.push_back(f); });
    pos += n;
  }
  expect_same(expected, chunked);
  TEST_ASSERT_EQUAL_UINT32(c.bad_checksum, d.counters().bad_checksum);
  TEST_ASSERT_EQUAL_UINT32(c.resyncs, d.counters().resyncs);
}

// Hostile streams, including ones biased toward header bytes.
void test_fuzz_random_bytes_match_reference() {
  static const uint8_t biased[] = {0xFC, 0xFC, 0x01, 0x30, 0x10, 0x62,
                                   0x00, 0x7A, 0x02, 0x03, 0x20, 0x21};
  Rng r{0xDEADBEEFu};
  for (int round = 0; round < 6; ++round) {
    Bytes s;
    for (int i = 0; i < 40000; ++i) {
      s.push_back(round < 2 ? static_cast<uint8_t>(r.next())
                            : biased[r.below(sizeof(biased))]);
    }
    // Plant valid frames so the biased rounds exercise delivery too.
    for (int i = 0; i < 200 && round >= 2; ++i) {
      Frame f = random_frame(r, r.below(kMaxPayload + 1));
      Bytes w = wire_of(f);
      const size_t at = r.below(static_cast<uint32_t>(s.size() - w.size()));
      std::memcpy(&s[at], w.data(), w.size());
    }
    Frames got = run_decoder(s);
    expect_same(reference_decode(s), got);
    for (const Frame& f : got) {
      TEST_ASSERT_TRUE(f.len <= kMaxPayload);
      WireBytes w = serialize(f);
      TEST_ASSERT_EQUAL_UINT8(f.len + 6, w.len);
      TEST_ASSERT_EQUAL_HEX8(checksum(w.data.data(), w.len - 1),
                             w.data[w.len - 1]);
    }
    if (round >= 2) TEST_ASSERT_TRUE(got.size() > 50);
  }
}

void test_reset_keeps_counters_and_drops_partial() {
  const v::Vec& r2 = v::kAll[11];
  Decoder d;
  Bytes bad = vec_bytes(r2);
  bad[5] ^= 1;
  decode_all(d, bad.data(), bad.size());
  TEST_ASSERT_EQUAL_UINT32(1, d.counters().bad_checksum);
  for (int i = 0; i < 10; ++i) d.feed(r2.bytes[i]);
  TEST_ASSERT_EQUAL_UINT(10, d.buffered());
  d.reset();
  TEST_ASSERT_EQUAL_UINT(0, d.buffered());
  TEST_ASSERT_EQUAL_UINT32(1, d.counters().bad_checksum);
  // The tail of the dropped frame is plain noise now.
  for (size_t i = 10; i < r2.len; ++i) TEST_ASSERT_FALSE(d.feed(r2.bytes[i]));
}

void run_decoder_tests() {
  RUN_TEST(test_all_vectors_back_to_back);
  RUN_TEST(test_identical_frames_back_to_back);
  RUN_TEST(test_random_chunking_equals_byte_at_a_time);
  RUN_TEST(test_corruption_every_byte_every_value);
  RUN_TEST(test_truncation_at_every_length);
  RUN_TEST(test_truncated_frame_alone_delivers_nothing);
  RUN_TEST(test_open_candidate_does_not_delay_next_frame);
  RUN_TEST(test_oversize_boundaries);
  RUN_TEST(test_oversize_then_valid_frame);
  RUN_TEST(test_maximum_size_frames);
  RUN_TEST(test_payload_full_of_start_bytes);
  RUN_TEST(test_bad_header_every_value);
  RUN_TEST(test_resync_after_stray_start_bytes);
  RUN_TEST(test_counters_per_failure_kind);
  RUN_TEST(test_fuzz_garbage_interleaved_with_valid_frames);
  RUN_TEST(test_fuzz_random_bytes_match_reference);
  RUN_TEST(test_reset_keeps_counters_and_drops_partial);
}
