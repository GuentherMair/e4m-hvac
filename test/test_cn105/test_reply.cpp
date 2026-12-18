#include <unity.h>

#include <cstring>

#include "cn105_reply_builder.hpp"
#include "e4m/cn105/decoder.hpp"
#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/cn105/reply.hpp"
#include "e4m/product_events.hpp"
#include "helpers.hpp"
#include "suites.hpp"
#include "vectors.hpp"

using namespace e4m;
using namespace e4m::cn105;
namespace rb = e4m::fakes::cn105_reply;
namespace v = cn105_vec;

namespace {

Frame to_frame(const WireBytes& w) { return frame_of(w.data.data(), w.len); }

// R2 / R3 / R4 / R6 / R7 with one wire offset replaced and checksum fixed.
Frame patched(const uint8_t* vec, size_t len, size_t offset, uint8_t value) {
  uint8_t b[kPacketLen];
  std::memcpy(b, vec, len);
  b[offset] = value;
  b[len - 1] = checksum(b, len - 1);
  return frame_of(b, len);
}

Frame raw_info(uint8_t info, size_t n, uint8_t fill = 0) {
  uint8_t p[kMaxPayload];
  std::memset(p, fill, sizeof(p));
  p[0] = info;
  auto f = make_frame(type::kInfoReply, p, n);
  return f ? *f : Frame{};
}

}  // namespace

void test_settings_round_trip_every_map_entry() {
  for (const auto& pw : kPowerMap)
    for (const auto& m : kModeMap)
      for (int isee = 0; isee < 2; ++isee) {
        rb::SettingsSpec s;
        s.s.power = pw.value;
        s.s.mode = m.value;
        s.s.isee = isee != 0;
        auto r = decode_settings(to_frame(rb::settings_reply(s)));
        TEST_ASSERT_TRUE(r.has_value());
        TEST_ASSERT_TRUE(r->power == pw.value);
        TEST_ASSERT_TRUE(r->mode == m.value);
        TEST_ASSERT_TRUE(r->isee == (isee != 0));
      }
  for (const auto& e : kFanMap) {
    rb::SettingsSpec s;
    s.s.fan = e.value;
    auto r = decode_settings(to_frame(rb::settings_reply(s)));
    TEST_ASSERT_TRUE(r.has_value() && r->fan == e.value);
  }
  for (const auto& e : kVaneMap) {
    rb::SettingsSpec s;
    s.s.vane = e.value;
    auto r = decode_settings(to_frame(rb::settings_reply(s)));
    TEST_ASSERT_TRUE(r.has_value() && r->vane == e.value);
  }
  for (const auto& e : kWideVaneMap)
    for (int adj = 0; adj < 2; ++adj) {
      rb::SettingsSpec s;
      s.s.wide_vane = e.value;
      s.wide_vane_adj = adj != 0;
      auto r = decode_settings(to_frame(rb::settings_reply(s)));
      TEST_ASSERT_TRUE(r.has_value());
      TEST_ASSERT_TRUE(r->wide_vane == e.value);
      TEST_ASSERT_EQUAL(adj != 0, r->wide_vane_adj);
    }
}

void test_settings_round_trip_every_setpoint() {
  for (int c = 16; c <= 31; ++c) {
    rb::SettingsSpec s;
    s.s.setpoint_c = static_cast<float>(c);
    auto r = decode_settings(to_frame(rb::settings_reply(s)));
    TEST_ASSERT_TRUE(r.has_value() && r->setpoint_c.has_value());
    TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(c), *r->setpoint_c);
    TEST_ASSERT_FALSE(r->extended_temp);
  }
  for (int half = 20; half <= 62; ++half) {
    rb::SettingsSpec s;
    s.extended = true;
    s.s.setpoint_c = static_cast<float>(half) / 2.0f;
    auto r = decode_settings(to_frame(rb::settings_reply(s)));
    TEST_ASSERT_TRUE(r.has_value() && r->setpoint_c.has_value());
    TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(half) / 2.0f, *r->setpoint_c);
    TEST_ASSERT_TRUE(r->extended_temp);
  }
}

// One unmapped byte nulls exactly its own field; the rest stay intact.
void test_settings_unmapped_byte_nulls_only_its_field() {
  struct Field {
    size_t offset;
    int which;
  };
  const Field fields[] = {{8, 0}, {11, 1}, {12, 2}, {15, 3}, {10, 4}};
  for (const Field& fd : fields) {
    for (unsigned b = 0; b < 256; ++b) {
      Frame f = patched(v::kR2, sizeof(v::kR2), fd.offset,
                        static_cast<uint8_t>(b));
      auto r = decode_settings(f);
      TEST_ASSERT_TRUE(r.has_value());
      bool mapped = false;
      switch (fd.which) {
        case 0:
          mapped = from_wire<Power>(static_cast<uint8_t>(b)).has_value();
          TEST_ASSERT_EQUAL(mapped, r->power.has_value());
          break;
        case 1:
          mapped = from_wire<Fan>(static_cast<uint8_t>(b)).has_value();
          TEST_ASSERT_EQUAL(mapped, r->fan.has_value());
          break;
        case 2:
          mapped = from_wire<Vane>(static_cast<uint8_t>(b)).has_value();
          TEST_ASSERT_EQUAL(mapped, r->vane.has_value());
          break;
        case 3:
          mapped = from_wire<WideVane>(b & 0x0F).has_value();
          TEST_ASSERT_EQUAL(mapped, r->wide_vane.has_value());
          break;
        default:
          mapped = legacy_setpoint_from_wire(static_cast<uint8_t>(b))
                       .has_value();
          TEST_ASSERT_EQUAL(mapped, r->setpoint_c.has_value());
          break;
      }
      TEST_ASSERT_EQUAL_UINT8(mapped ? 0 : 1, r->unmapped);
      // Untouched fields keep their R2 values.
      if (fd.which != 0) TEST_ASSERT_TRUE(r->power == Power::On);
      if (fd.which != 1) TEST_ASSERT_TRUE(r->fan == Fan::L2);
      if (fd.which != 2) TEST_ASSERT_TRUE(r->vane == Vane::Auto);
      if (fd.which != 3) TEST_ASSERT_TRUE(r->wide_vane == WideVane::C);
      if (fd.which != 4) TEST_ASSERT_EQUAL_FLOAT(22.0f, *r->setpoint_c);
      TEST_ASSERT_TRUE(r->mode == Mode::Cool);
    }
  }
}

// P[4] > 0x08 means iSee and mode byte - 0x08.
void test_settings_mode_byte_every_value() {
  for (unsigned b = 0; b < 256; ++b) {
    Frame f = patched(v::kR2, sizeof(v::kR2), 9, static_cast<uint8_t>(b));
    auto r = decode_settings(f);
    TEST_ASSERT_TRUE(r.has_value());
    const bool isee = b > 0x08;
    const uint8_t mode_byte = static_cast<uint8_t>(isee ? b - 0x08 : b);
    auto want = from_wire<Mode>(mode_byte);
    TEST_ASSERT_EQUAL(want.has_value(), r->mode.has_value());
    if (want) {
      TEST_ASSERT_TRUE(*want == *r->mode);
      TEST_ASSERT_TRUE(r->isee == isee);
      TEST_ASSERT_EQUAL_UINT8(0, r->unmapped);
    } else {
      TEST_ASSERT_FALSE(r->isee.has_value());
      TEST_ASSERT_EQUAL_UINT8(1, r->unmapped);
    }
  }
  const struct {
    uint8_t wire;
    Mode mode;
    bool isee;
  } doc[] = {{0x09, Mode::Heat, true}, {0x0A, Mode::Dry, true},
             {0x0B, Mode::Cool, true}, {0x0F, Mode::Fan, true},
             {0x10, Mode::Auto, true}, {0x08, Mode::Auto, false}};
  for (const auto& d : doc) {
    auto r = decode_settings(patched(v::kR2, sizeof(v::kR2), 9, d.wire));
    TEST_ASSERT_TRUE(r->mode == d.mode);
    TEST_ASSERT_TRUE(r->isee == d.isee);
  }
}

void test_settings_wide_vane_nibbles() {
  for (unsigned hi = 0; hi < 16; ++hi) {
    Frame f = patched(v::kR2, sizeof(v::kR2), 15,
                      static_cast<uint8_t>((hi << 4) | 0x03));
    auto r = decode_settings(f);
    TEST_ASSERT_TRUE(r.has_value());
    TEST_ASSERT_EQUAL(hi == 8, r->wide_vane_adj);  // only 8 sets the flag
    TEST_ASSERT_TRUE(r->wide_vane == WideVane::C);
  }
}

// The extended byte wins over P[5]; an unusable one is not guessed around.
void test_settings_extended_setpoint_rules() {
  for (unsigned b = 1; b < 256; ++b) {
    Frame f = patched(v::kR3, sizeof(v::kR3), 16, static_cast<uint8_t>(b));
    auto r = decode_settings(f);
    TEST_ASSERT_TRUE(r.has_value());
    const bool ok = b >= 148 && b <= 190;
    TEST_ASSERT_EQUAL(ok, r->setpoint_c.has_value());
    TEST_ASSERT_EQUAL(ok, r->extended_temp);
    if (ok) TEST_ASSERT_EQUAL_FLOAT((static_cast<float>(b) - 128) / 2,
                                    *r->setpoint_c);
    TEST_ASSERT_EQUAL_UINT8(ok ? 0 : 1, r->unmapped);
  }
  // Zero extended byte falls back to the legacy field.
  auto r = decode_settings(patched(v::kR3, sizeof(v::kR3), 16, 0x00));
  TEST_ASSERT_FALSE(r->extended_temp);
  TEST_ASSERT_TRUE(r->setpoint_c.has_value());
  TEST_ASSERT_EQUAL_FLOAT(31.0f, *r->setpoint_c);  // P[5] = 0
}

void test_settings_payload_length_limits() {
  TEST_ASSERT_FALSE(decode_settings(raw_info(0x02, 0)).has_value());
  for (size_t n = 1; n < 12; ++n) {
    TEST_ASSERT_FALSE(decode_settings(raw_info(0x02, n)).has_value());
  }
  // Exactly up to P[11]: fine. Longer than usual: fine.
  TEST_ASSERT_TRUE(decode_settings(raw_info(0x02, 12)).has_value());
  TEST_ASSERT_TRUE(decode_settings(raw_info(0x02, 16)).has_value());
  TEST_ASSERT_TRUE(decode_settings(raw_info(0x02, 32)).has_value());
}

void test_settings_rejects_wrong_kind() {
  Frame f = raw_info(0x02, 16);
  TEST_ASSERT_TRUE(decode_settings(f).has_value());
  f.payload[0] = 0x03;
  TEST_ASSERT_FALSE(decode_settings(f).has_value());
  f = raw_info(0x02, 16);
  f.type = type::kSetReply;
  TEST_ASSERT_FALSE(decode_settings(f).has_value());
  f.type = type::kInfoReq;
  TEST_ASSERT_FALSE(decode_settings(f).has_value());
}

void test_room_temp_legacy_every_byte() {
  for (unsigned b = 0; b < 256; ++b) {
    Frame f = patched(v::kR5, sizeof(v::kR5), 8, static_cast<uint8_t>(b));
    auto r = decode_room_temp(f);
    TEST_ASSERT_TRUE(r.has_value());
    TEST_ASSERT_FALSE(r->from_extended);
    if (b <= 31) {
      TEST_ASSERT_TRUE(r->temp_c.has_value());
      TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(10 + b), *r->temp_c);
      TEST_ASSERT_EQUAL_UINT8(0, r->unmapped);
    } else {
      TEST_ASSERT_FALSE(r->temp_c.has_value());  // not "10"
      TEST_ASSERT_EQUAL_UINT8(1, r->unmapped);
    }
  }
}

void test_room_temp_extended_preferred() {
  for (unsigned b = 1; b < 256; ++b) {
    // R5 has a legacy 22 C; any non-zero extended byte takes over.
    Frame f = patched(v::kR5, sizeof(v::kR5), 11, static_cast<uint8_t>(b));
    auto r = decode_room_temp(f);
    TEST_ASSERT_TRUE(r.has_value());
    if (b >= 128) {
      TEST_ASSERT_TRUE(r->temp_c.has_value());
      TEST_ASSERT_EQUAL_FLOAT((static_cast<float>(b) - 128) / 2, *r->temp_c);
      TEST_ASSERT_TRUE(r->from_extended);
      TEST_ASSERT_EQUAL_UINT8(0, r->unmapped);
    } else {
      TEST_ASSERT_FALSE(r->temp_c.has_value());
      TEST_ASSERT_EQUAL_UINT8(1, r->unmapped);
    }
  }
}

void test_room_temp_round_trip() {
  for (int half = 20; half <= 82; ++half) {
    const float t = static_cast<float>(half) / 2.0f;
    auto r = decode_room_temp(to_frame(rb::room_temp_reply(t, true)));
    TEST_ASSERT_TRUE(r.has_value() && r->temp_c.has_value());
    TEST_ASSERT_EQUAL_FLOAT(t, *r->temp_c);
  }
  for (int c = 10; c <= 41; ++c) {
    auto r = decode_room_temp(
        to_frame(rb::room_temp_reply(static_cast<float>(c), false)));
    TEST_ASSERT_TRUE(r.has_value() && r->temp_c.has_value());
    TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(c), *r->temp_c);
  }
}

void test_room_temp_short_or_wrong() {
  for (size_t n = 0; n < 7; ++n) {
    TEST_ASSERT_FALSE(decode_room_temp(raw_info(0x03, n)).has_value());
  }
  TEST_ASSERT_TRUE(decode_room_temp(raw_info(0x03, 7)).has_value());
  TEST_ASSERT_FALSE(decode_room_temp(raw_info(0x02, 16)).has_value());
}

void test_status_every_byte() {
  for (unsigned b = 0; b < 256; ++b) {
    auto r = decode_status(
        to_frame(rb::status_reply(static_cast<uint8_t>(b), b & 1)));
    TEST_ASSERT_TRUE(r.has_value());
    TEST_ASSERT_EQUAL_UINT8(b, r->compressor_hz);
    TEST_ASSERT_EQUAL(b & 1, r->operating);
    Frame f = patched(v::kR6, sizeof(v::kR6), 9, static_cast<uint8_t>(b));
    TEST_ASSERT_EQUAL(b != 0, decode_status(f)->operating);
  }
  for (size_t n = 0; n < 5; ++n) {
    TEST_ASSERT_FALSE(decode_status(raw_info(0x06, n)).has_value());
  }
  TEST_ASSERT_TRUE(decode_status(raw_info(0x06, 5)).has_value());
  TEST_ASSERT_FALSE(decode_status(raw_info(0x05, 16)).has_value());
}

void test_timers_round_trip_and_unmapped() {
  for (const auto& e : kTimerModeMap) {
    auto r = decode_timers(
        to_frame(rb::timers_reply(e.value, 10, 250, 2550, 0)));
    TEST_ASSERT_TRUE(r.has_value());
    TEST_ASSERT_TRUE(r->mode == e.value);
    TEST_ASSERT_EQUAL_UINT16(10, r->on_set_min);
    TEST_ASSERT_EQUAL_UINT16(250, r->off_set_min);
    TEST_ASSERT_EQUAL_UINT16(2550, r->on_remaining_min);
    TEST_ASSERT_EQUAL_UINT16(0, r->off_remaining_min);
  }
  for (unsigned b = 0; b < 256; ++b) {
    auto r = decode_timers(
        patched(v::kR7, sizeof(v::kR7), 8, static_cast<uint8_t>(b)));
    TEST_ASSERT_TRUE(r.has_value());
    const bool mapped = b <= 3;
    TEST_ASSERT_EQUAL(mapped, r->mode.has_value());
    TEST_ASSERT_EQUAL_UINT8(mapped ? 0 : 1, r->unmapped);
    TEST_ASSERT_EQUAL_UINT16(60, r->on_set_min);
  }
  for (size_t n = 0; n < 8; ++n) {
    TEST_ASSERT_FALSE(decode_timers(raw_info(0x05, n)).has_value());
  }
  TEST_ASSERT_TRUE(decode_timers(raw_info(0x05, 8)).has_value());
}

void test_info_type_classification() {
  const struct {
    uint8_t p0;
    bool known;
  } cases[] = {{0x02, true}, {0x03, true}, {0x04, true}, {0x05, true},
               {0x06, true}, {0x09, true}, {0x00, false}, {0x01, false},
               {0x07, false}, {0x20, false}, {0x22, false}, {0xFF, false}};
  for (const auto& c : cases) {
    auto t = info_type(raw_info(c.p0, 16));
    TEST_ASSERT_EQUAL(c.known, t.has_value());
    if (c.known) TEST_ASSERT_EQUAL_HEX8(c.p0, static_cast<uint8_t>(*t));
  }
  TEST_ASSERT_FALSE(info_type(raw_info(0x02, 0)).has_value());
}

// 7A and 61 are accepted at every length the frame layer allows.
void test_connect_and_ack_any_length() {
  for (size_t n = 0; n <= kMaxPayload; ++n) {
    uint8_t p[kMaxPayload] = {};
    Frame c = *make_frame(type::kConnectReply, p, n);
    Frame a = *make_frame(type::kSetReply, p, n);
    TEST_ASSERT_TRUE(is_connect_reply(c) && !is_set_ack(c));
    TEST_ASSERT_TRUE(is_set_ack(a) && !is_connect_reply(a));
    // They also survive the stream decoder.
    WireBytes wc = serialize(c);
    TEST_ASSERT_TRUE(is_connect_reply(to_frame(wc)));
    WireBytes wa = serialize(a);
    TEST_ASSERT_TRUE(is_set_ack(to_frame(wa)));
  }
  TEST_ASSERT_TRUE(is_set_ack(to_frame(rb::set_ack(true))));
  TEST_ASSERT_TRUE(is_set_ack(to_frame(rb::set_ack(false))));
  TEST_ASSERT_TRUE(is_connect_reply(to_frame(rb::connect_reply())));
}

void run_reply_tests() {
  RUN_TEST(test_settings_round_trip_every_map_entry);
  RUN_TEST(test_settings_round_trip_every_setpoint);
  RUN_TEST(test_settings_unmapped_byte_nulls_only_its_field);
  RUN_TEST(test_settings_mode_byte_every_value);
  RUN_TEST(test_settings_wide_vane_nibbles);
  RUN_TEST(test_settings_extended_setpoint_rules);
  RUN_TEST(test_settings_payload_length_limits);
  RUN_TEST(test_settings_rejects_wrong_kind);
  RUN_TEST(test_room_temp_legacy_every_byte);
  RUN_TEST(test_room_temp_extended_preferred);
  RUN_TEST(test_room_temp_round_trip);
  RUN_TEST(test_room_temp_short_or_wrong);
  RUN_TEST(test_status_every_byte);
  RUN_TEST(test_timers_round_trip_and_unmapped);
  RUN_TEST(test_info_type_classification);
  RUN_TEST(test_connect_and_ack_any_length);
}
