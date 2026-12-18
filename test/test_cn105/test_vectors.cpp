#include <unity.h>

#include <cstring>

#include "e4m/cn105/decoder.hpp"
#include "e4m/cn105/encode.hpp"
#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/cn105/reply.hpp"
#include "e4m/product_events.hpp"
#include "helpers.hpp"
#include "suites.hpp"
#include "vectors.hpp"

using namespace e4m;
using namespace e4m::cn105;
namespace v = cn105_vec;

namespace {

template <size_t N, size_t M>
void expect_bytes(const uint8_t (&want)[M], const std::array<uint8_t, N>& got) {
  static_assert(N == M, "length mismatch");
  TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got.data(), N);
}

SettingsPatch patch_v4() {
  SettingsPatch p;
  p.power = Power::On;
  p.mode = Mode::Cool;
  p.setpoint_c = 22.0f;
  p.fan = Fan::L2;
  return p;
}

}  // namespace

void test_checksum_of_every_vector() {
  for (size_t i = 0; i < v::kAllCount; ++i) {
    const v::Vec& vec = v::kAll[i];
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(vec.bytes[vec.len - 1],
                                   checksum(vec.bytes, vec.len - 1),
                                   vec.name);
    unsigned sum = 0;
    for (size_t k = 0; k < vec.len; ++k) sum += vec.bytes[k];
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(0xFC, sum & 0xFF, vec.name);
  }
}

void test_checksum_worked_examples() {
  const uint8_t connect[] = {0xFC, 0x5A, 0x01, 0x30, 0x02, 0xCA, 0x01};
  TEST_ASSERT_EQUAL_HEX8(0xA8, checksum(connect, sizeof(connect)));
  TEST_ASSERT_EQUAL_HEX8(0xFC, checksum(connect, 0));
}

void test_encode_connect_request_v1() {
  expect_bytes(v::kV1, encode_connect_request());
}

void test_encode_info_requests() {
  expect_bytes(v::kV2, encode_info_request(InfoType::Settings));
  expect_bytes(v::kV3, encode_info_request(InfoType::RoomTemp));
}

void test_info_request_checksum_table() {
  const struct {
    uint8_t type;
    uint8_t checksum;
  } table[] = {{0x04, 0x79}, {0x05, 0x78}, {0x06, 0x77},
               {0x09, 0x74}, {0x20, 0x5D}, {0x22, 0x5B}};
  for (const auto& t : table) {
    Packet22 p = encode_info_request_raw(t.type);
    TEST_ASSERT_EQUAL_HEX8(0xFC, p[0]);
    TEST_ASSERT_EQUAL_HEX8(0x42, p[1]);
    TEST_ASSERT_EQUAL_HEX8(0x10, p[4]);
    TEST_ASSERT_EQUAL_HEX8(t.type, p[5]);
    for (size_t i = 6; i < 21; ++i) TEST_ASSERT_EQUAL_HEX8(0, p[i]);
    TEST_ASSERT_EQUAL_HEX8(t.checksum, p[21]);
  }
}

void test_encode_set_vectors_v4_to_v8() {
  auto v4 = encode_set(patch_v4(), SetContext{});
  TEST_ASSERT_TRUE(v4.has_value());
  expect_bytes(v::kV4, *v4);

  SettingsPatch p5;
  p5.setpoint_c = 22.5f;
  auto v5 = encode_set(p5, SetContext{true, false});
  TEST_ASSERT_TRUE(v5.has_value());
  expect_bytes(v::kV5, *v5);

  SettingsPatch p6;
  p6.wide_vane = WideVane::R;
  auto v6 = encode_set(p6, SetContext{false, true});
  TEST_ASSERT_TRUE(v6.has_value());
  expect_bytes(v::kV6, *v6);

  SettingsPatch p7;
  p7.power = Power::Off;
  auto v7 = encode_set(p7, SetContext{});
  TEST_ASSERT_TRUE(v7.has_value());
  expect_bytes(v::kV7, *v7);

  SettingsPatch p8;
  p8.vane = Vane::Swing;
  auto v8 = encode_set(p8, SetContext{});
  TEST_ASSERT_TRUE(v8.has_value());
  expect_bytes(v::kV8, *v8);
}

void test_encode_remote_temp_vectors_v9_v10() {
  expect_bytes(v::kV9, encode_remote_temp(22.5f));
  expect_bytes(v::kV10, encode_remote_temp(std::nullopt));
}

// Every vector is a valid frame for the stream decoder, byte-exact.
void test_decoder_accepts_every_vector() {
  for (size_t i = 0; i < v::kAllCount; ++i) {
    const v::Vec& vec = v::kAll[i];
    Decoder d;
    auto frames = decode_all(d, vec.bytes, vec.len);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(1, frames.size(), vec.name);
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(vec.bytes[1], frames[0].type, vec.name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(vec.len - 6, frames[0].len, vec.name);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(vec.bytes + 5, frames[0].payload.data(),
                                 frames[0].len);
    WireBytes w = serialize(frames[0]);
    TEST_ASSERT_EQUAL_UINT8(vec.len, w.len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(vec.bytes, w.data.data(), vec.len);
    TEST_ASSERT_EQUAL_UINT32(0, d.counters().bad_checksum);
  }
}

void test_decode_r1_connect_reply() {
  Frame f = frame_of(v::kR1, sizeof(v::kR1));
  TEST_ASSERT_TRUE(is_connect_reply(f));
  TEST_ASSERT_FALSE(is_set_ack(f));
  TEST_ASSERT_FALSE(info_type(f).has_value());
}

void test_decode_r2_settings_legacy() {
  Frame f = frame_of(v::kR2, sizeof(v::kR2));
  TEST_ASSERT_TRUE(info_type(f) == InfoType::Settings);
  auto r = decode_settings(f);
  TEST_ASSERT_TRUE(r.has_value());
  TEST_ASSERT_TRUE(r->power == Power::On);
  TEST_ASSERT_TRUE(r->mode == Mode::Cool);
  TEST_ASSERT_TRUE(r->isee == false);
  TEST_ASSERT_TRUE(r->setpoint_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(22.0f, *r->setpoint_c);
  TEST_ASSERT_TRUE(r->fan == Fan::L2);
  TEST_ASSERT_TRUE(r->vane == Vane::Auto);
  TEST_ASSERT_TRUE(r->wide_vane == WideVane::C);
  TEST_ASSERT_FALSE(r->wide_vane_adj);
  TEST_ASSERT_FALSE(r->extended_temp);
  TEST_ASSERT_EQUAL_UINT8(0, r->unmapped);
}

void test_decode_r3_settings_extended_isee_adj() {
  Frame f = frame_of(v::kR3, sizeof(v::kR3));
  auto r = decode_settings(f);
  TEST_ASSERT_TRUE(r.has_value());
  TEST_ASSERT_TRUE(r->power == Power::On);
  TEST_ASSERT_TRUE(r->mode == Mode::Auto);
  TEST_ASSERT_TRUE(r->isee == true);
  TEST_ASSERT_TRUE(r->setpoint_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(22.5f, *r->setpoint_c);
  TEST_ASSERT_TRUE(r->fan == Fan::Auto);
  TEST_ASSERT_TRUE(r->vane == Vane::Swing);
  TEST_ASSERT_TRUE(r->wide_vane == WideVane::C);
  TEST_ASSERT_TRUE(r->wide_vane_adj);
  TEST_ASSERT_TRUE(r->extended_temp);
  TEST_ASSERT_EQUAL_UINT8(0, r->unmapped);
}

void test_decode_r4_r5_room_temp() {
  Frame f4 = frame_of(v::kR4, sizeof(v::kR4));
  TEST_ASSERT_TRUE(info_type(f4) == InfoType::RoomTemp);
  auto r4 = decode_room_temp(f4);
  TEST_ASSERT_TRUE(r4.has_value() && r4->temp_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(22.5f, *r4->temp_c);
  TEST_ASSERT_TRUE(r4->from_extended);

  auto r5 = decode_room_temp(frame_of(v::kR5, sizeof(v::kR5)));
  TEST_ASSERT_TRUE(r5.has_value() && r5->temp_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(22.0f, *r5->temp_c);
  TEST_ASSERT_FALSE(r5->from_extended);
}

void test_decode_r6_status() {
  Frame f = frame_of(v::kR6, sizeof(v::kR6));
  TEST_ASSERT_TRUE(info_type(f) == InfoType::Status);
  auto r = decode_status(f);
  TEST_ASSERT_TRUE(r.has_value());
  TEST_ASSERT_EQUAL_UINT8(30, r->compressor_hz);
  TEST_ASSERT_TRUE(r->operating);
}

void test_decode_r7_timers() {
  Frame f = frame_of(v::kR7, sizeof(v::kR7));
  TEST_ASSERT_TRUE(info_type(f) == InfoType::Timers);
  auto r = decode_timers(f);
  TEST_ASSERT_TRUE(r.has_value());
  TEST_ASSERT_TRUE(r->mode == TimerMode::Both);
  TEST_ASSERT_EQUAL_UINT16(60, r->on_set_min);
  TEST_ASSERT_EQUAL_UINT16(120, r->off_set_min);
  TEST_ASSERT_EQUAL_UINT16(30, r->on_remaining_min);
  TEST_ASSERT_EQUAL_UINT16(90, r->off_remaining_min);
}

void test_decode_r8_r9_set_ack() {
  Frame f8 = frame_of(v::kR8, sizeof(v::kR8));
  Frame f9 = frame_of(v::kR9, sizeof(v::kR9));
  TEST_ASSERT_TRUE(is_set_ack(f8));
  TEST_ASSERT_TRUE(is_set_ack(f9));
  TEST_ASSERT_EQUAL_UINT8(16, f8.len);
  TEST_ASSERT_EQUAL_UINT8(1, f9.len);
  TEST_ASSERT_FALSE(is_connect_reply(f8));
}

// Replies and requests are not interchangeable.
void test_reply_decoders_reject_other_frames() {
  Frame r2 = frame_of(v::kR2, sizeof(v::kR2));
  TEST_ASSERT_FALSE(decode_room_temp(r2).has_value());
  TEST_ASSERT_FALSE(decode_status(r2).has_value());
  TEST_ASSERT_FALSE(decode_timers(r2).has_value());
  Frame v2 = frame_of(v::kV2, sizeof(v::kV2));
  TEST_ASSERT_FALSE(decode_settings(v2).has_value());
  TEST_ASSERT_FALSE(info_type(v2).has_value());
}

void test_make_frame_limits() {
  uint8_t p[kMaxPayload + 1] = {};
  TEST_ASSERT_TRUE(make_frame(0x62, p, 0).has_value());
  TEST_ASSERT_TRUE(make_frame(0x62, nullptr, 0).has_value());
  TEST_ASSERT_TRUE(make_frame(0x62, p, kMaxPayload).has_value());
  TEST_ASSERT_FALSE(make_frame(0x62, p, kMaxPayload + 1).has_value());
  TEST_ASSERT_FALSE(make_frame(0x62, p, 255).has_value());
  TEST_ASSERT_FALSE(make_frame(0x62, nullptr, 1).has_value());
}

// A hand-built Frame with a bad length cannot overrun the wire image.
void test_serialize_clamps_bogus_length() {
  Frame f;
  f.type = 0x62;
  f.len = 200;
  WireBytes w = serialize(f);
  TEST_ASSERT_EQUAL_UINT8(kMaxFrameLen, w.len);
  TEST_ASSERT_EQUAL_HEX8(kMaxPayload, w.data[4]);
  TEST_ASSERT_EQUAL_HEX8(checksum(w.data.data(), kMaxFrameLen - 1),
                         w.data[kMaxFrameLen - 1]);
}

void test_frame_accessors_are_bounds_safe() {
  Frame f = frame_of(v::kR2, sizeof(v::kR2));
  TEST_ASSERT_TRUE(f.has(15));
  TEST_ASSERT_FALSE(f.has(16));
  TEST_ASSERT_EQUAL_HEX8(0x02, f[0]);
  TEST_ASSERT_EQUAL_HEX8(0x00, f[16]);
  TEST_ASSERT_EQUAL_HEX8(0x00, f[255]);
}

void run_vector_tests() {
  RUN_TEST(test_make_frame_limits);
  RUN_TEST(test_serialize_clamps_bogus_length);
  RUN_TEST(test_frame_accessors_are_bounds_safe);
  RUN_TEST(test_checksum_of_every_vector);
  RUN_TEST(test_checksum_worked_examples);
  RUN_TEST(test_encode_connect_request_v1);
  RUN_TEST(test_encode_info_requests);
  RUN_TEST(test_info_request_checksum_table);
  RUN_TEST(test_encode_set_vectors_v4_to_v8);
  RUN_TEST(test_encode_remote_temp_vectors_v9_v10);
  RUN_TEST(test_decoder_accepts_every_vector);
  RUN_TEST(test_decode_r1_connect_reply);
  RUN_TEST(test_decode_r2_settings_legacy);
  RUN_TEST(test_decode_r3_settings_extended_isee_adj);
  RUN_TEST(test_decode_r4_r5_room_temp);
  RUN_TEST(test_decode_r6_status);
  RUN_TEST(test_decode_r7_timers);
  RUN_TEST(test_decode_r8_r9_set_ack);
  RUN_TEST(test_reply_decoders_reject_other_frames);
}
