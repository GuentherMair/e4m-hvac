#include <unity.h>

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

#include "e4m/ota/upload_session.hpp"
#include "e4m/ports.hpp"
#include "e4m/types.hpp"
#include "fake_clock.hpp"
#include "ota_fake_writer.hpp"
#include "ota_test_util.hpp"

using e4m::OtaState;
using e4m::fakes::FakeClock;
using e4m::fakes::OtaFakeSink;
using e4m::fakes::OtaFakeWriter;
using e4m::ota::HeaderResult;
using e4m::ota::kHeaderBytesNeeded;
using e4m::ota::UploadResult;
using e4m::ota::UploadSession;
using otatest::kProject;
using otatest::make_image;

namespace {

constexpr size_t kSlot = 64 * 1024;
constexpr uint64_t kSecond = 1'000'000;

struct Rig {
  OtaFakeWriter writer{kSlot};
  OtaFakeSink sink;
  FakeClock clock;
  UploadSession session{writer, sink, clock, kProject};
};

#define ASSERT_RESULT(expected, actual) \
  TEST_ASSERT_EQUAL_INT(int(expected), int(actual))

UploadResult feed_all(Rig& r, const std::vector<uint8_t>& img,
                      size_t chunk) {
  UploadResult res = UploadResult::Ok;
  for (size_t at = 0; at < img.size() && res == UploadResult::Ok;) {
    const size_t n = chunk < img.size() - at ? chunk : img.size() - at;
    res = r.session.feed(img.data() + at, n);
    at += n;
  }
  return res;
}

void expect_untouched(const Rig& r) {
  TEST_ASSERT_EQUAL_UINT(0, r.writer.begin_calls);
  TEST_ASSERT_EQUAL_UINT(0, r.writer.write_calls);
  TEST_ASSERT_EQUAL_UINT(0, r.writer.end_calls);
  TEST_ASSERT_EQUAL_UINT(0, r.writer.abort_calls);
  TEST_ASSERT_FALSE(r.writer.boot_selected);
}

// ---- begin() ---------------------------------------------------------

struct BeginCase {
  const char* name;
  std::optional<uint64_t> length;
  UploadResult expect;
};

void test_begin_length_table() {
  const BeginCase cases[] = {
      {"missing", std::nullopt, UploadResult::MissingLength},
      {"zero", 0, UploadResult::MissingLength},
      {"1 byte", 1, UploadResult::TooSmall},
      {"header-1", kHeaderBytesNeeded - 1, UploadResult::TooSmall},
      {"header", kHeaderBytesNeeded, UploadResult::Ok},
      {"header+1", kHeaderBytesNeeded + 1, UploadResult::Ok},
      {"slot-1", kSlot - 1, UploadResult::Ok},
      {"slot", kSlot, UploadResult::Ok},
      {"slot+1", kSlot + 1, UploadResult::TooLarge},
      {"4 GiB", 1ull << 32, UploadResult::TooLarge},
      {"u64 max", UINT64_MAX, UploadResult::TooLarge},
  };
  for (const BeginCase& c : cases) {
    Rig r;
    const UploadResult got = r.session.begin(c.length);
    TEST_ASSERT_EQUAL_INT_MESSAGE(int(c.expect), int(got), c.name);
    // begin() alone never touches the slot.
    expect_untouched(r);
    if (c.expect == UploadResult::Ok) {
      ASSERT_RESULT(OtaState::Receiving, r.session.state());
      TEST_ASSERT_EQUAL_UINT64(*c.length, r.session.total());
    } else {
      ASSERT_RESULT(OtaState::Failed, r.session.state());
      ASSERT_RESULT(c.expect, r.session.error());
      ASSERT_RESULT(OtaState::Failed, r.sink.updates.back().state);
    }
  }
}

void test_rejected_begin_blocks_everything_after() {
  Rig r;
  ASSERT_RESULT(UploadResult::TooLarge, r.session.begin(kSlot + 1));
  const auto img = make_image();
  ASSERT_RESULT(UploadResult::TooLarge,
                r.session.feed(img.data(), img.size()));
  ASSERT_RESULT(UploadResult::TooLarge, r.session.finish());
  ASSERT_RESULT(UploadResult::WrongState, r.session.begin(img.size()));
  expect_untouched(r);
}

void test_calls_out_of_order() {
  Rig r;
  const auto img = make_image();
  ASSERT_RESULT(UploadResult::WrongState,
                r.session.feed(img.data(), img.size()));
  ASSERT_RESULT(UploadResult::WrongState, r.session.finish());
  r.session.abort();
  ASSERT_RESULT(OtaState::Idle, r.session.state());
  TEST_ASSERT_TRUE(r.sink.updates.empty());
  expect_untouched(r);
  // The session is still usable afterwards.
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::WrongState, r.session.begin(img.size()));
  ASSERT_RESULT(OtaState::Receiving, r.session.state());
}

// ---- happy path ------------------------------------------------------

void test_full_upload_in_various_chunk_sizes() {
  const auto img = make_image(10000);
  for (size_t chunk :
       {size_t(1), size_t(7), size_t(111), size_t(112), size_t(113),
        size_t(1460), size_t(4096), size_t(10000)}) {
    Rig r;
    ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
    ASSERT_RESULT(UploadResult::Ok, feed_all(r, img, chunk));
    ASSERT_RESULT(UploadResult::Ok, r.session.finish());

    ASSERT_RESULT(OtaState::Done, r.session.state());
    ASSERT_RESULT(UploadResult::Ok, r.session.error());
    ASSERT_RESULT(HeaderResult::Ok, r.session.header_result());
    TEST_ASSERT_EQUAL_UINT(1, r.writer.begin_calls);
    TEST_ASSERT_EQUAL_UINT(img.size(), r.writer.begin_total);
    TEST_ASSERT_EQUAL_UINT(1, r.writer.end_calls);
    TEST_ASSERT_EQUAL_UINT(0, r.writer.abort_calls);
    TEST_ASSERT_TRUE(r.writer.boot_selected);
    TEST_ASSERT_EQUAL_UINT(img.size(), r.writer.data.size());
    TEST_ASSERT_EQUAL_MEMORY(img.data(), r.writer.data.data(), img.size());
    TEST_ASSERT_EQUAL_UINT64(img.size(), r.session.received());
    TEST_ASSERT_EQUAL_UINT8(100, r.session.percent());
  }
}

void test_every_split_point_writes_the_exact_image() {
  const auto img = make_image(300);
  for (size_t k = 0; k <= img.size(); ++k) {
    Rig r;
    ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
    ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), k));
    ASSERT_RESULT(UploadResult::Ok,
                  r.session.feed(img.data() + k, img.size() - k));
    ASSERT_RESULT(UploadResult::Ok, r.session.finish());
    TEST_ASSERT_EQUAL_UINT(img.size(), r.writer.data.size());
    TEST_ASSERT_EQUAL_MEMORY(img.data(), r.writer.data.data(), img.size());
    TEST_ASSERT_TRUE(r.writer.boot_selected);
  }
}

void test_image_of_exactly_the_slot_size() {
  const auto img = make_image(kSlot);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, feed_all(r, img, 4096));
  ASSERT_RESULT(UploadResult::Ok, r.session.finish());
  TEST_ASSERT_TRUE(r.writer.boot_selected);
}

void test_image_of_exactly_the_header_size() {
  const auto img = make_image(256);
  const std::vector<uint8_t> tiny(img.begin(),
                                  img.begin() + kHeaderBytesNeeded);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(tiny.size()));
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(tiny.data(), tiny.size()));
  ASSERT_RESULT(UploadResult::Ok, r.session.finish());
  TEST_ASSERT_EQUAL_UINT(tiny.size(), r.writer.data.size());
}

// ---- header gate -----------------------------------------------------

void test_nothing_is_written_before_the_header_is_accepted() {
  const auto img = make_image();
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok,
                r.session.feed(img.data(), kHeaderBytesNeeded - 1));
  TEST_ASSERT_EQUAL_UINT(0, r.writer.begin_calls);
  TEST_ASSERT_EQUAL_UINT(0, r.writer.write_calls);
  ASSERT_RESULT(HeaderResult::NeedMore, r.session.header_result());

  ASSERT_RESULT(UploadResult::Ok,
                r.session.feed(img.data() + kHeaderBytesNeeded - 1, 1));
  TEST_ASSERT_EQUAL_UINT(1, r.writer.begin_calls);
  TEST_ASSERT_EQUAL_UINT(1, r.writer.write_calls);
  TEST_ASSERT_EQUAL_UINT(kHeaderBytesNeeded, r.writer.data.size());
  TEST_ASSERT_EQUAL_UINT64(kHeaderBytesNeeded, r.session.received());
}

void test_header_and_tail_in_one_chunk_are_written_in_order() {
  const auto img = make_image(1000);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), 50));
  ASSERT_RESULT(UploadResult::Ok,
                r.session.feed(img.data() + 50, img.size() - 50));
  TEST_ASSERT_EQUAL_UINT(1, r.writer.begin_calls);
  TEST_ASSERT_EQUAL_UINT(img.size(), r.writer.data.size());
  TEST_ASSERT_EQUAL_MEMORY(img.data(), r.writer.data.data(), img.size());
}

struct BadImageCase {
  const char* name;
  size_t offset;
  uint8_t value;
  HeaderResult expect;
};

void test_bad_headers_are_rejected_without_touching_the_slot() {
  const BadImageCase cases[] = {
      {"magic", otatest::kOffMagic, 0x00, HeaderResult::BadMagic},
      {"segments", otatest::kOffSegments, 0, HeaderResult::BadMagic},
      {"chip", otatest::kOffChip, 0x02, HeaderResult::WrongChip},
      {"descriptor", otatest::kOffDescMagic, 0x00, HeaderResult::BadDescriptor},
      {"project", otatest::kOffProject, 'X', HeaderResult::WrongProject},
  };
  for (const BadImageCase& c : cases) {
    auto img = make_image(8000);
    img[c.offset] = c.value;
    for (size_t chunk : {size_t(1), size_t(100), size_t(4096), size_t(8000)}) {
      Rig r;
      ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
      const UploadResult res = feed_all(r, img, chunk);
      TEST_ASSERT_EQUAL_INT_MESSAGE(int(UploadResult::BadImage), int(res),
                                    c.name);
      ASSERT_RESULT(c.expect, r.session.header_result());
      ASSERT_RESULT(OtaState::Failed, r.session.state());
      ASSERT_RESULT(UploadResult::BadImage, r.session.error());
      // The slot was never opened, so nothing to abort or erase.
      expect_untouched(r);
      // Rest of the body is refused, still no writes.
      ASSERT_RESULT(UploadResult::BadImage,
                    r.session.feed(img.data(), img.size()));
      ASSERT_RESULT(UploadResult::BadImage, r.session.finish());
      expect_untouched(r);
    }
  }
}

void test_truncated_header_only_fails_at_finish() {
  const auto img = make_image();
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), 100));
  ASSERT_RESULT(UploadResult::Truncated, r.session.finish());
  ASSERT_RESULT(OtaState::Failed, r.session.state());
  expect_untouched(r);
}

// ---- failure handling ------------------------------------------------

void test_begin_failure_aborts_and_stops() {
  const auto img = make_image();
  Rig r;
  r.writer.fail_begin = true;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::BeginFailed,
                r.session.feed(img.data(), img.size()));
  TEST_ASSERT_EQUAL_UINT(0, r.writer.write_calls);
  TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);
  ASSERT_RESULT(OtaState::Failed, r.session.state());
  // Never keeps writing after Update.begin() failed (legacy defect).
  ASSERT_RESULT(UploadResult::BeginFailed,
                r.session.feed(img.data(), img.size()));
  ASSERT_RESULT(UploadResult::BeginFailed, r.session.finish());
  TEST_ASSERT_EQUAL_UINT(1, r.writer.begin_calls);
  TEST_ASSERT_EQUAL_UINT(0, r.writer.write_calls);
  TEST_ASSERT_EQUAL_UINT(0, r.writer.end_calls);
  TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);
  TEST_ASSERT_FALSE(r.writer.boot_selected);
}

void test_write_failure_on_every_call_number() {
  const auto img = make_image(8192);
  // Chunk 1 = call 1 (header) + call 2 (tail), then one call per chunk.
  for (unsigned fail_on = 1; fail_on <= 4; ++fail_on) {
    Rig r;
    r.writer.fail_write_on_call = fail_on;
    ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
    const UploadResult res = feed_all(r, img, 1000);
    ASSERT_RESULT(UploadResult::WriteFailed, res);
    ASSERT_RESULT(OtaState::Failed, r.session.state());
    TEST_ASSERT_EQUAL_UINT(fail_on, r.writer.write_calls);
    TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);

    const unsigned writes = r.writer.write_calls;
    const size_t stored = r.writer.data.size();
    for (int i = 0; i < 5; ++i) {
      ASSERT_RESULT(UploadResult::WriteFailed,
                    r.session.feed(img.data(), 100));
    }
    ASSERT_RESULT(UploadResult::WriteFailed, r.session.finish());
    r.session.abort();
    TEST_ASSERT_EQUAL_UINT(writes, r.writer.write_calls);
    TEST_ASSERT_EQUAL_UINT(stored, r.writer.data.size());
    TEST_ASSERT_EQUAL_UINT(0, r.writer.end_calls);
    TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);
    TEST_ASSERT_FALSE(r.writer.boot_selected);
  }
}

void test_end_failure_keeps_the_running_image() {
  const auto img = make_image();
  Rig r;
  r.writer.fail_end = true;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, feed_all(r, img, 1000));
  ASSERT_RESULT(UploadResult::VerifyFailed, r.session.finish());
  ASSERT_RESULT(OtaState::Failed, r.session.state());
  TEST_ASSERT_FALSE(r.writer.boot_selected);
  TEST_ASSERT_EQUAL_UINT(1, r.writer.end_calls);
  TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);
  // The failure is reported, never "success".
  const size_t n = r.sink.updates.size();
  ASSERT_RESULT(OtaState::Verifying, r.sink.updates[n - 2].state);
  ASSERT_RESULT(OtaState::Failed, r.sink.updates.back().state);
  TEST_ASSERT_EQUAL_UINT(0, r.sink.count(OtaState::Done));
  // finish() twice does not call end() twice.
  ASSERT_RESULT(UploadResult::VerifyFailed, r.session.finish());
  TEST_ASSERT_EQUAL_UINT(1, r.writer.end_calls);
}

void test_more_bytes_than_declared() {
  const auto img = make_image(300);
  // One oversized chunk.
  {
    Rig r;
    ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size() - 1));
    ASSERT_RESULT(UploadResult::Overrun,
                  r.session.feed(img.data(), img.size()));
    ASSERT_RESULT(OtaState::Failed, r.session.state());
    TEST_ASSERT_EQUAL_UINT(0, r.writer.write_calls);
    TEST_ASSERT_FALSE(r.writer.boot_selected);
  }
  // Extra byte after a complete body, before finish().
  {
    Rig r;
    ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
    ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), img.size()));
    const unsigned writes = r.writer.write_calls;
    ASSERT_RESULT(UploadResult::Overrun, r.session.feed(img.data(), 1));
    TEST_ASSERT_EQUAL_UINT(writes, r.writer.write_calls);
    TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);
    ASSERT_RESULT(UploadResult::Overrun, r.session.finish());
    TEST_ASSERT_EQUAL_UINT(0, r.writer.end_calls);
    TEST_ASSERT_FALSE(r.writer.boot_selected);
  }
  // Overrun while still in the header phase (declared == header size).
  {
    const std::vector<uint8_t> big = make_image(300);
    Rig r;
    ASSERT_RESULT(UploadResult::Ok, r.session.begin(kHeaderBytesNeeded));
    ASSERT_RESULT(UploadResult::Overrun,
                  r.session.feed(big.data(), kHeaderBytesNeeded + 1));
    TEST_ASSERT_EQUAL_UINT(0, r.writer.begin_calls);
    TEST_ASSERT_EQUAL_UINT(0, r.writer.write_calls);
  }
}

void test_finish_before_all_bytes_is_truncated() {
  const auto img = make_image(5000);
  for (size_t sent : {size_t(112), size_t(113), size_t(2500), size_t(4999)}) {
    Rig r;
    ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
    ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), sent));
    ASSERT_RESULT(UploadResult::Truncated, r.session.finish());
    ASSERT_RESULT(OtaState::Failed, r.session.state());
    TEST_ASSERT_EQUAL_UINT(0, r.writer.end_calls);
    TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);
    TEST_ASSERT_FALSE(r.writer.boot_selected);
  }
}

void test_peer_disconnect_aborts_once() {
  const auto img = make_image(5000);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), 2000));
  r.session.abort();
  ASSERT_RESULT(OtaState::Failed, r.session.state());
  ASSERT_RESULT(UploadResult::Aborted, r.session.error());
  TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);
  const unsigned writes = r.writer.write_calls;
  ASSERT_RESULT(UploadResult::Aborted,
                r.session.feed(img.data() + 2000, 3000));
  ASSERT_RESULT(UploadResult::Aborted, r.session.finish());
  r.session.abort();
  TEST_ASSERT_EQUAL_UINT(writes, r.writer.write_calls);
  TEST_ASSERT_EQUAL_UINT(1, r.writer.abort_calls);
  TEST_ASSERT_FALSE(r.writer.boot_selected);
  ASSERT_RESULT(OtaState::Failed, r.sink.updates.back().state);
}

void test_peer_disconnect_before_the_slot_was_opened() {
  const auto img = make_image(5000);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), 50));
  r.session.abort();
  ASSERT_RESULT(OtaState::Failed, r.session.state());
  expect_untouched(r);
}

void test_abort_after_success_changes_nothing() {
  const auto img = make_image();
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, feed_all(r, img, 4096));
  ASSERT_RESULT(UploadResult::Ok, r.session.finish());
  const size_t updates = r.sink.updates.size();
  r.session.abort();
  ASSERT_RESULT(OtaState::Done, r.session.state());
  TEST_ASSERT_EQUAL_UINT(0, r.writer.abort_calls);
  TEST_ASSERT_TRUE(r.writer.boot_selected);
  TEST_ASSERT_EQUAL_UINT(updates, r.sink.updates.size());
  ASSERT_RESULT(UploadResult::WrongState, r.session.feed(img.data(), 1));
  ASSERT_RESULT(UploadResult::WrongState, r.session.finish());
  TEST_ASSERT_EQUAL_UINT(1, r.writer.end_calls);
}

void test_zero_length_chunks_are_ignored() {
  const auto img = make_image();
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(nullptr, 0));
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), 0));
  ASSERT_RESULT(UploadResult::Ok, feed_all(r, img, 1000));
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(nullptr, 0));
  ASSERT_RESULT(UploadResult::Ok, r.session.finish());
  TEST_ASSERT_EQUAL_UINT(img.size(), r.writer.data.size());
}

// ---- state sink and progress ----------------------------------------

void test_state_sequence_of_a_fast_upload() {
  const auto img = make_image(10000);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::Ok, feed_all(r, img, 1000));  // clock frozen
  ASSERT_RESULT(UploadResult::Ok, r.session.finish());
  const auto& u = r.sink.updates;
  TEST_ASSERT_EQUAL_UINT(3, u.size());
  ASSERT_RESULT(OtaState::Receiving, u[0].state);
  TEST_ASSERT_EQUAL_UINT8(0, u[0].percent);
  ASSERT_RESULT(OtaState::Verifying, u[1].state);
  TEST_ASSERT_EQUAL_UINT8(100, u[1].percent);
  ASSERT_RESULT(OtaState::Done, u[2].state);
  TEST_ASSERT_EQUAL_UINT8(100, u[2].percent);
}

void test_failure_reports_failed_with_the_last_percent() {
  const auto img = make_image(10000);
  Rig r;
  r.writer.fail_write_on_call = 6;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  ASSERT_RESULT(UploadResult::WriteFailed, feed_all(r, img, 1000));
  const auto& last = r.sink.updates.back();
  ASSERT_RESULT(OtaState::Failed, last.state);
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count(OtaState::Failed));
  // Chunk 1 takes two writes (header, tail); chunks 2-4 one each.
  TEST_ASSERT_EQUAL_UINT8(40, last.percent);
}

void test_progress_is_limited_to_one_update_per_second() {
  const auto img = make_image(10000);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  // 100 B per step = 1 % per step. Updates only after >= 1 s.
  size_t at = 0;
  auto step = [&](uint64_t advance_us) {
    r.clock.advance_us(advance_us);
    ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data() + at, 100));
    at += 100;
  };
  // First chunk holds the 112 byte header back; percent counts it.
  step(0);                       // 1 %
  step(0);                       // 2 %
  TEST_ASSERT_EQUAL_UINT(1, r.sink.updates.size());  // only Receiving 0
  step(kSecond - 1);             // 3 %, 999999 us since begin
  TEST_ASSERT_EQUAL_UINT(1, r.sink.updates.size());
  step(1);                       // 4 %, exactly 1 s since begin
  TEST_ASSERT_EQUAL_UINT(2, r.sink.updates.size());
  TEST_ASSERT_EQUAL_UINT8(4, r.sink.updates.back().percent);
  step(kSecond - 1);             // 5 %, 999999 us since last update
  TEST_ASSERT_EQUAL_UINT(2, r.sink.updates.size());
  step(2 * kSecond);             // 6 %
  TEST_ASSERT_EQUAL_UINT(3, r.sink.updates.size());
  TEST_ASSERT_EQUAL_UINT8(6, r.sink.updates.back().percent);
  ASSERT_RESULT(OtaState::Receiving, r.sink.updates.back().state);
}

void test_progress_needs_a_one_percent_change() {
  const auto img = make_image(kSlot);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  // 10 B steps on a 64 KiB image never change the percentage quickly.
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data(), 200));
  r.clock.advance_us(10 * kSecond);
  ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data() + 200, 10));
  TEST_ASSERT_EQUAL_UINT(1, r.sink.updates.size());  // 0 % -> 0 %
  r.clock.advance_us(10 * kSecond);
  ASSERT_RESULT(UploadResult::Ok,
                r.session.feed(img.data() + 210, 1000));  // 1.8 % -> 1 %
  TEST_ASSERT_EQUAL_UINT(2, r.sink.updates.size());
  TEST_ASSERT_EQUAL_UINT8(1, r.sink.updates.back().percent);
  r.clock.advance_us(10 * kSecond);
  ASSERT_RESULT(UploadResult::Ok,
                r.session.feed(img.data() + 1210, 100));  // still 1 %
  TEST_ASSERT_EQUAL_UINT(2, r.sink.updates.size());
}

void test_percent_follows_received_bytes() {
  const auto img = make_image(10000);
  Rig r;
  ASSERT_RESULT(UploadResult::Ok, r.session.begin(img.size()));
  size_t at = 0;
  for (size_t n : {size_t(50), size_t(62), size_t(4888), size_t(5000)}) {
    ASSERT_RESULT(UploadResult::Ok, r.session.feed(img.data() + at, n));
    at += n;
    TEST_ASSERT_EQUAL_UINT8(at * 100 / img.size(), r.session.percent());
  }
  TEST_ASSERT_EQUAL_UINT8(100, r.session.percent());
}

}  // namespace

void run_upload_session_tests() {
  RUN_TEST(test_begin_length_table);
  RUN_TEST(test_rejected_begin_blocks_everything_after);
  RUN_TEST(test_calls_out_of_order);
  RUN_TEST(test_full_upload_in_various_chunk_sizes);
  RUN_TEST(test_every_split_point_writes_the_exact_image);
  RUN_TEST(test_image_of_exactly_the_slot_size);
  RUN_TEST(test_image_of_exactly_the_header_size);
  RUN_TEST(test_nothing_is_written_before_the_header_is_accepted);
  RUN_TEST(test_header_and_tail_in_one_chunk_are_written_in_order);
  RUN_TEST(test_bad_headers_are_rejected_without_touching_the_slot);
  RUN_TEST(test_truncated_header_only_fails_at_finish);
  RUN_TEST(test_begin_failure_aborts_and_stops);
  RUN_TEST(test_write_failure_on_every_call_number);
  RUN_TEST(test_end_failure_keeps_the_running_image);
  RUN_TEST(test_more_bytes_than_declared);
  RUN_TEST(test_finish_before_all_bytes_is_truncated);
  RUN_TEST(test_peer_disconnect_aborts_once);
  RUN_TEST(test_peer_disconnect_before_the_slot_was_opened);
  RUN_TEST(test_abort_after_success_changes_nothing);
  RUN_TEST(test_zero_length_chunks_are_ignored);
  RUN_TEST(test_state_sequence_of_a_fast_upload);
  RUN_TEST(test_failure_reports_failed_with_the_last_percent);
  RUN_TEST(test_progress_is_limited_to_one_update_per_second);
  RUN_TEST(test_progress_needs_a_one_percent_change);
  RUN_TEST(test_percent_follows_received_bytes);
}
