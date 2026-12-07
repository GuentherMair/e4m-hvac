#include <unity.h>

#include <cstdint>
#include <string>
#include <vector>

#include "e4m/logbus/bus.hpp"
#include "e4m/logbus/redact.hpp"
#include "e4m/logbus/ring.hpp"

using e4m::logbus::Bus;
using e4m::logbus::Entry;
using e4m::logbus::ILogSink;
using e4m::logbus::LevelFilter;
using e4m::logbus::Level;

namespace {

class RecordingSink final : public ILogSink {
 public:
  void on_line(const Entry& e) override {
    seqs.push_back(e.seq);
    texts.emplace_back(e.text);
    levels.push_back(e.level);
    times.push_back(e.t_us);
  }
  std::vector<uint32_t> seqs;
  std::vector<std::string> texts;
  std::vector<Level> levels;
  std::vector<uint64_t> times;
};

}  // namespace

void test_level_filter_defaults_and_allows() {
  LevelFilter f;
  TEST_ASSERT_TRUE(f.min() == Level::Info);
  TEST_ASSERT_TRUE(f.allows(Level::Error));
  TEST_ASSERT_TRUE(f.allows(Level::Warn));
  TEST_ASSERT_TRUE(f.allows(Level::Info));
  TEST_ASSERT_FALSE(f.allows(Level::Debug));
  f.set_min(Level::Debug);
  TEST_ASSERT_TRUE(f.allows(Level::Debug));
  f.set_min(Level::Error);
  TEST_ASSERT_TRUE(f.allows(Level::Error));
  TEST_ASSERT_FALSE(f.allows(Level::Warn));
}

void test_bus_filters_by_level() {
  Bus<256> bus;
  RecordingSink sink;
  TEST_ASSERT_TRUE(bus.add_sink(&sink));
  bus.log(Level::Debug, "d", 1);
  bus.log(Level::Info, "i", 2);
  bus.log(Level::Warn, "w", 3);
  bus.log(Level::Error, "e", 4);
  TEST_ASSERT_EQUAL_UINT(3, sink.seqs.size());
  TEST_ASSERT_EQUAL_STRING("i", sink.texts[0].c_str());

  bus.set_level(Level::Debug);
  TEST_ASSERT_TRUE(bus.level() == Level::Debug);
  bus.log(Level::Debug, "d2", 5);
  TEST_ASSERT_EQUAL_UINT(4, sink.seqs.size());
  TEST_ASSERT_EQUAL_STRING("d2", sink.texts[3].c_str());
  TEST_ASSERT_EQUAL_UINT(4, bus.ring().newest_seq());
}

void test_filtered_lines_never_reach_ring_or_sinks() {
  Bus<256> bus;
  RecordingSink sink;
  bus.add_sink(&sink);
  bus.set_level(Level::Error);
  bus.log(Level::Info, "quiet", 1);
  TEST_ASSERT_EQUAL_UINT(0, sink.seqs.size());
  TEST_ASSERT_EQUAL_UINT32(0, bus.ring().newest_seq());
}

void test_fan_out_to_all_sinks_in_order() {
  Bus<256> bus;
  RecordingSink a;
  RecordingSink b;
  TEST_ASSERT_TRUE(bus.add_sink(&a));
  TEST_ASSERT_TRUE(bus.add_sink(&b));
  bus.log(Level::Info, "one", 10);
  bus.log(Level::Warn, "two", 20);

  for (const RecordingSink* s : {&a, &b}) {
    TEST_ASSERT_EQUAL_UINT(2, s->seqs.size());
    TEST_ASSERT_EQUAL_UINT32(1, s->seqs[0]);
    TEST_ASSERT_EQUAL_UINT32(2, s->seqs[1]);
    TEST_ASSERT_EQUAL_UINT64(20, s->times[1]);
    TEST_ASSERT_TRUE(s->levels[1] == Level::Warn);
  }
  TEST_ASSERT_EQUAL_UINT(2, bus.ring().newest_seq());
}

void test_sinks_see_redacted_text_only() {
  Bus<256> bus;
  RecordingSink sink;
  bus.add_sink(&sink);
  bus.log(Level::Info, "psk=topsecret", 0);
  TEST_ASSERT_EQUAL_STRING("psk=*********", sink.texts[0].c_str());

  const auto snap = [&bus](uint32_t since) {
    std::string out;
    bus.ring().snapshot(since, [&out](const Entry& e) {
      out.assign(e.text.data(), e.text.size());
    });
    return out;
  };
  TEST_ASSERT_EQUAL_STRING("psk=*********", snap(0).c_str());
}

void test_sink_registration_limits() {
  Bus<256> bus;
  RecordingSink s[5];
  TEST_ASSERT_FALSE(bus.add_sink(nullptr));
  TEST_ASSERT_TRUE(bus.add_sink(&s[0]));
  TEST_ASSERT_FALSE(bus.add_sink(&s[0]));  // duplicate
  TEST_ASSERT_TRUE(bus.add_sink(&s[1]));
  TEST_ASSERT_TRUE(bus.add_sink(&s[2]));
  TEST_ASSERT_TRUE(bus.add_sink(&s[3]));
  TEST_ASSERT_FALSE(bus.add_sink(&s[4]));  // only four slots
}

void test_remove_sink_stops_delivery_and_frees_slot() {
  Bus<256> bus;
  RecordingSink a;
  RecordingSink b;
  RecordingSink c;
  RecordingSink d;
  RecordingSink e;
  bus.add_sink(&a);
  bus.add_sink(&b);
  bus.add_sink(&c);
  bus.add_sink(&d);
  bus.log(Level::Info, "first", 0);
  bus.remove_sink(&b);
  bus.remove_sink(&e);  // never registered: no-op
  bus.log(Level::Info, "second", 0);

  TEST_ASSERT_EQUAL_UINT(2, a.seqs.size());
  TEST_ASSERT_EQUAL_UINT(1, b.seqs.size());
  TEST_ASSERT_EQUAL_UINT(2, c.seqs.size());

  TEST_ASSERT_TRUE(bus.add_sink(&e));  // freed slot is reusable
  bus.log(Level::Info, "third", 0);
  TEST_ASSERT_EQUAL_UINT(1, e.seqs.size());
  TEST_ASSERT_EQUAL_UINT32(3, e.seqs[0]);
}

void test_bus_without_sinks_still_stores() {
  Bus<256> bus;
  bus.log(Level::Info, "kept", 0);
  TEST_ASSERT_EQUAL_UINT32(1, bus.ring().newest_seq());
}

void run_bus_tests() {
  RUN_TEST(test_level_filter_defaults_and_allows);
  RUN_TEST(test_bus_filters_by_level);
  RUN_TEST(test_filtered_lines_never_reach_ring_or_sinks);
  RUN_TEST(test_fan_out_to_all_sinks_in_order);
  RUN_TEST(test_sinks_see_redacted_text_only);
  RUN_TEST(test_sink_registration_limits);
  RUN_TEST(test_remove_sink_stops_delivery_and_frees_slot);
  RUN_TEST(test_bus_without_sinks_still_stores);
}
