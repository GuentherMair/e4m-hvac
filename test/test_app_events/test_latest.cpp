#include <unity.h>

#include <cstdint>
#include <cstring>

#include "e4m/bus.hpp"
#include "e4m/bus_latest.hpp"
#include "e4m/events.hpp"

namespace {

using e4m::bus::Base;
using e4m::bus::LatestStore;

struct CountLock {
  int depth = 0;
  int entered = 0;
  int max_depth = 0;
  void enter() {
    ++entered;
    if (++depth > max_depth) max_depth = depth;
  }
  void exit() { --depth; }
};

using Store = LatestStore<CountLock>;
using W = Store::Write;

constexpr int32_t kStatus = static_cast<int32_t>(e4m::HvacEvent::Status);
constexpr int32_t kSettings = static_cast<int32_t>(e4m::HvacEvent::Settings);
constexpr int32_t kReading = static_cast<int32_t>(e4m::SensorEvent::Reading);
constexpr int32_t kRssi = static_cast<int32_t>(e4m::NetEvent::Rssi);

e4m::HvacStatusEvt status(float room_c, uint16_t hz) {
  e4m::HvacStatusEvt e{};
  e.status.room_temp_c = room_c;
  e.status.compressor_hz = hz;
  return e;
}

W write(Store& s, const e4m::HvacStatusEvt& e) {
  return s.write(Base::Hvac, kStatus, &e, sizeof e);
}

e4m::HvacStatusEvt read_status(Store& s) {
  e4m::HvacStatusEvt out{};
  size_t n = 0;
  TEST_ASSERT_TRUE(s.take(Base::Hvac, kStatus, &out, n));
  TEST_ASSERT_EQUAL_UINT32(sizeof out, n);
  return out;
}

}  // namespace

void test_latest_table_lists_exactly_the_four_value_events() {
  using namespace e4m::bus;
  TEST_ASSERT_EQUAL_UINT32(4, kLatestCount);
  TEST_ASSERT_TRUE(latest_index(Base::Hvac, kSettings) >= 0);
  TEST_ASSERT_TRUE(latest_index(Base::Hvac, kStatus) >= 0);
  TEST_ASSERT_TRUE(latest_index(Base::Sensor, kReading) >= 0);
  TEST_ASSERT_TRUE(latest_index(Base::Net, kRssi) >= 0);
}

void test_latest_table_leaves_commands_links_and_one_shots_alone() {
  using namespace e4m::bus;
  const struct {
    Base base;
    int32_t id;
  } never[] = {
      {Base::Cmd, static_cast<int32_t>(e4m::CmdEvent::HvacSet)},
      {Base::Cmd, static_cast<int32_t>(e4m::CmdEvent::RemoteTemp)},
      {Base::Cmd, static_cast<int32_t>(e4m::CmdEvent::OutdoorTemp)},
      {Base::Hvac, static_cast<int32_t>(e4m::HvacEvent::CmdResult)},
      {Base::Hvac, static_cast<int32_t>(e4m::HvacEvent::Packet)},
      {Base::Hvac, static_cast<int32_t>(e4m::HvacEvent::Link)},
      {Base::Sensor, static_cast<int32_t>(e4m::SensorEvent::Present)},
      {Base::Net, static_cast<int32_t>(e4m::NetEvent::StaUp)},
      {Base::Net, static_cast<int32_t>(e4m::NetEvent::StaDown)},
      {Base::Net, static_cast<int32_t>(e4m::NetEvent::ApUp)},
      {Base::Net, static_cast<int32_t>(e4m::NetEvent::ApDown)},
      {Base::Sys, static_cast<int32_t>(e4m::SysEvent::BootDone)},
      {Base::Sys, static_cast<int32_t>(e4m::SysEvent::ConfigChanged)},
      {Base::Sys, static_cast<int32_t>(e4m::SysEvent::OtaStateChanged)},
      {Base::Mqtt, static_cast<int32_t>(e4m::MqttEvent::Link)},
      {Base::Ui, static_cast<int32_t>(e4m::UiEvent::BtnSetup)},
      {Base::Ui, static_cast<int32_t>(e4m::UiEvent::BtnReset)},
  };
  for (const auto& n : never) {
    TEST_ASSERT_EQUAL_INT(-1, latest_index(n.base, n.id));
  }
  // The same id number under another base is another event.
  TEST_ASSERT_EQUAL_INT(-1, latest_index(Base::Sensor, kStatus));
  TEST_ASSERT_EQUAL_INT(-1, latest_index(Base::Hvac, 99));
  TEST_ASSERT_EQUAL_INT(-1, latest_index(Base::Hvac, -1));
}

void test_latest_slot_sizes_are_the_payload_sizes() {
  using namespace e4m::bus;
  TEST_ASSERT_EQUAL_UINT32(sizeof(e4m::HvacSettingsEvt),
                           latest_size(Base::Hvac, kSettings));
  TEST_ASSERT_EQUAL_UINT32(sizeof(e4m::HvacStatusEvt),
                           latest_size(Base::Hvac, kStatus));
  TEST_ASSERT_EQUAL_UINT32(sizeof(e4m::SensorReading),
                           latest_size(Base::Sensor, kReading));
  TEST_ASSERT_EQUAL_UINT32(sizeof(e4m::NetRssi),
                           latest_size(Base::Net, kRssi));
  TEST_ASSERT_EQUAL_UINT32(0, latest_size(Base::Cmd, 0));
}

void test_latest_write_while_idle_asks_for_a_post() {
  CountLock lock;
  Store s(lock);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(21.5f, 30))));
  TEST_ASSERT_EQUAL_UINT32(0, s.coalesced());
}

void test_latest_write_while_pending_is_absorbed_and_counted() {
  CountLock lock;
  Store s(lock);
  write(s, status(20.0f, 10));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::Absorbed),
                        static_cast<int>(write(s, status(21.0f, 20))));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::Absorbed),
                        static_cast<int>(write(s, status(22.0f, 30))));
  TEST_ASSERT_EQUAL_UINT32(2, s.coalesced());
}

void test_latest_reader_sees_the_last_value_written() {
  CountLock lock;
  Store s(lock);
  write(s, status(20.0f, 10));
  write(s, status(21.0f, 20));
  write(s, status(22.5f, 30));
  const e4m::HvacStatusEvt got = read_status(s);
  TEST_ASSERT_EQUAL_FLOAT(22.5f, got.status.room_temp_c);
  TEST_ASSERT_EQUAL_UINT16(30, got.status.compressor_hz);
}

void test_latest_failed_post_resets_the_flag_so_the_next_write_posts() {
  CountLock lock;
  Store s(lock);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(20.0f, 1))));
  s.clear_pending(Base::Hvac, kStatus);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(21.0f, 2))));
  TEST_ASSERT_EQUAL_UINT32(0, s.coalesced());
  TEST_ASSERT_EQUAL_FLOAT(21.0f, read_status(s).status.room_temp_c);
}

// The loop dequeues a notification for a base nobody listens to yet: no
// subscriber calls take(), yet later values must still be queued.
void test_latest_a_dequeued_notification_with_no_subscriber_does_not_stick() {
  CountLock lock;
  Store s(lock);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(20.0f, 1))));
  s.clear_pending(Base::Hvac, kStatus);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(21.0f, 2))));
  // A late subscriber's first delivery is the newest value.
  TEST_ASSERT_EQUAL_FLOAT(21.0f, read_status(s).status.room_temp_c);
}

void test_latest_clear_pending_ignores_normal_ids() {
  CountLock lock;
  Store s(lock);
  write(s, status(20.0f, 1));
  s.clear_pending(Base::Cmd, 0);
  s.clear_pending(Base::Sensor, kStatus);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::Absorbed),
                        static_cast<int>(write(s, status(21.0f, 2))));
}

void test_latest_a_dispatch_reopens_the_slot_for_a_new_post() {
  CountLock lock;
  Store s(lock);
  write(s, status(20.0f, 1));
  read_status(s);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(21.0f, 2))));
}

// Two subscribers, a write between their calls: the value is not lost.
void test_latest_write_between_two_subscribers_is_posted_again() {
  CountLock lock;
  Store s(lock);
  write(s, status(20.0f, 1));
  TEST_ASSERT_EQUAL_FLOAT(20.0f, read_status(s).status.room_temp_c);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(23.0f, 9))));
  // The second subscriber of the first notification may already see it.
  TEST_ASSERT_EQUAL_FLOAT(23.0f, read_status(s).status.room_temp_c);
  // The second notification delivers the same value again, never an older.
  TEST_ASSERT_EQUAL_FLOAT(23.0f, read_status(s).status.room_temp_c);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(24.0f, 9))));
}

void test_latest_wrong_size_is_rejected_and_changes_nothing() {
  CountLock lock;
  Store s(lock);
  write(s, status(20.0f, 1));
  const e4m::HvacStatusEvt big[2] = {status(1.0f, 1), status(2.0f, 2)};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::BadSize),
                        static_cast<int>(s.write(Base::Hvac, kStatus, big,
                                                 sizeof big)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::BadSize),
                        static_cast<int>(s.write(Base::Hvac, kStatus, big,
                                                 sizeof(big[0]) - 1)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::BadSize),
                        static_cast<int>(s.write(Base::Hvac, kStatus, nullptr,
                                                 0)));
  TEST_ASSERT_EQUAL_UINT32(0, s.coalesced());
  TEST_ASSERT_EQUAL_FLOAT(20.0f, read_status(s).status.room_temp_c);
}

void test_latest_bad_size_does_not_set_the_pending_flag() {
  CountLock lock;
  Store s(lock);
  const uint8_t junk[3] = {1, 2, 3};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::BadSize),
                        static_cast<int>(s.write(Base::Hvac, kStatus, junk, 3)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(20.0f, 1))));
}

void test_latest_other_ids_are_not_touched() {
  CountLock lock;
  Store s(lock);
  const e4m::HvacCmdResult r{1, e4m::CmdResult::Applied, e4m::CmdReason::None};
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(W::NotLatest),
      static_cast<int>(s.write(Base::Hvac,
                               static_cast<int32_t>(e4m::HvacEvent::CmdResult),
                               &r, sizeof r)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::NotLatest),
                        static_cast<int>(s.write(Base::Sys, 0, nullptr, 0)));
  size_t n = 7;
  uint8_t out[8] = {};
  TEST_ASSERT_FALSE(s.take(Base::Hvac,
                           static_cast<int32_t>(e4m::HvacEvent::CmdResult),
                           out, n));
  TEST_ASSERT_EQUAL_UINT32(7, n);
  TEST_ASSERT_EQUAL_UINT32(0, s.coalesced());
  TEST_ASSERT_EQUAL_INT(0, lock.entered);
}

void test_latest_each_id_has_its_own_slot_and_flag() {
  CountLock lock;
  Store s(lock);
  e4m::SensorReading rd{};
  rd.reading.t_c = 19.25f;
  rd.reading.at_us = 0x1122334455667788ull;
  const e4m::NetRssi rssi{-61};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(W::PostNeeded),
                        static_cast<int>(write(s, status(20.0f, 1))));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(W::PostNeeded),
      static_cast<int>(s.write(Base::Sensor, kReading, &rd, sizeof rd)));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(W::PostNeeded),
      static_cast<int>(s.write(Base::Net, kRssi, &rssi, sizeof rssi)));
  e4m::SensorReading got_rd{};
  size_t n = 0;
  TEST_ASSERT_TRUE(s.take(Base::Sensor, kReading, &got_rd, n));
  TEST_ASSERT_EQUAL_UINT32(sizeof got_rd, n);
  TEST_ASSERT_EQUAL_FLOAT(19.25f, got_rd.reading.t_c);
  TEST_ASSERT_TRUE(0x1122334455667788ull == got_rd.reading.at_us);
  e4m::NetRssi got_rssi{};
  TEST_ASSERT_TRUE(s.take(Base::Net, kRssi, &got_rssi, n));
  TEST_ASSERT_EQUAL_UINT32(1, n);
  TEST_ASSERT_EQUAL_INT8(-61, got_rssi.rssi);
  TEST_ASSERT_EQUAL_FLOAT(20.0f, read_status(s).status.room_temp_c);
}

void test_latest_settings_round_trip_keeps_every_byte() {
  CountLock lock;
  Store s(lock);
  e4m::HvacSettingsEvt in{};
  std::memset(&in, 0xA5, sizeof in);
  s.write(Base::Hvac, kSettings, &in, sizeof in);
  e4m::HvacSettingsEvt out{};
  size_t n = 0;
  TEST_ASSERT_TRUE(s.take(Base::Hvac, kSettings, &out, n));
  TEST_ASSERT_EQUAL_UINT32(sizeof in, n);
  TEST_ASSERT_EQUAL_MEMORY(&in, &out, sizeof in);
}

void test_latest_lock_is_balanced_and_never_nested() {
  CountLock lock;
  Store s(lock);
  write(s, status(20.0f, 1));
  write(s, status(21.0f, 2));
  s.clear_pending(Base::Hvac, kStatus);
  read_status(s);
  const uint8_t junk[2] = {1, 2};
  s.write(Base::Hvac, kStatus, junk, 2);
  s.write(Base::Cmd, 0, junk, 2);
  TEST_ASSERT_EQUAL_INT(0, lock.depth);
  TEST_ASSERT_EQUAL_INT(1, lock.max_depth);
  TEST_ASSERT_TRUE(lock.entered > 0);
}

void test_latest_take_before_any_write_hands_out_a_zeroed_slot() {
  CountLock lock;
  Store s(lock);
  e4m::HvacStatusEvt out = status(9.0f, 9);
  size_t n = 0;
  TEST_ASSERT_TRUE(s.take(Base::Hvac, kStatus, &out, n));
  TEST_ASSERT_EQUAL_UINT32(sizeof out, n);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, out.status.room_temp_c);
  TEST_ASSERT_EQUAL_UINT16(0, out.status.compressor_hz);
}
