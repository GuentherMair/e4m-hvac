#include <unity.h>

#include <cstdint>
#include <vector>

#include "e4m/settings/settings.hpp"
#include "e4m/settings/volatile_store.hpp"
#include "e4m/types.hpp"
#include "settings_fake_sink.hpp"
#include "settings_fake_store.hpp"

using namespace e4m::settings;
using e4m::ConfigGroup;
using e4m::fakes::FakeStore;
using e4m::fakes::RecordingSink;

namespace {

const DeviceContext kCtx{{0x24, 0x0A, 0xC4, 0x0A, 0xF1, 0xB2}};

std::vector<uint8_t> bytes(size_t n, uint8_t fill = 0x5A) {
  return std::vector<uint8_t>(n, fill);
}

}  // namespace

// Safe mode must never read a possibly corrupt NVS and never overwrite it.
void test_volatile_reads_see_nothing_of_the_backing_store() {
  FakeStore nvs;
  nvs.put_raw("net", bytes(20));
  VolatileStore v(&nvs);
  uint8_t buf[64];
  size_t len = 0;
  TEST_ASSERT_FALSE(v.read("net", buf, sizeof buf, &len));
  TEST_ASSERT_EQUAL_UINT(0, nvs.reads());
}

// A crash loop must not reopen the unauthenticated setup: the admin record
// is the one thing safe mode still reads from the real storage.
void test_the_kept_key_is_read_through_and_the_rest_is_hidden() {
  FakeStore nvs;
  nvs.put_raw("auth", bytes(12, 0x11));
  nvs.put_raw("net", bytes(20));
  VolatileStore v(&nvs, "auth");
  uint8_t buf[64] = {};
  size_t len = 0;
  TEST_ASSERT_TRUE(v.read("auth", buf, sizeof buf, &len));
  TEST_ASSERT_EQUAL_UINT(12, len);
  TEST_ASSERT_EQUAL_HEX8(0x11, buf[0]);
  TEST_ASSERT_FALSE(v.read("net", buf, sizeof buf, &len));
  TEST_ASSERT_FALSE(v.read("auth2", buf, sizeof buf, &len));  // exact match
  // Still never written: the new value shadows it in RAM.
  const auto d = bytes(5, 0x22);
  TEST_ASSERT_TRUE(v.write("auth", d.data(), d.size()));
  TEST_ASSERT_EQUAL_UINT(0, nvs.write_attempts());
  TEST_ASSERT_TRUE(v.read("auth", buf, sizeof buf, &len));
  TEST_ASSERT_EQUAL_UINT(5, len);
  TEST_ASSERT_EQUAL_HEX8(0x22, buf[0]);
  TEST_ASSERT_EQUAL_HEX8(0x11, nvs.raw("auth")[0]);
}

void test_a_missing_or_failing_kept_key_reads_as_missing() {
  FakeStore nvs;
  VolatileStore v(&nvs, "auth");
  uint8_t buf[8];
  size_t len = 0;
  TEST_ASSERT_FALSE(v.read("auth", buf, sizeof buf, &len));
  nvs.put_raw("auth", bytes(4));
  nvs.fail_reads(true);
  TEST_ASSERT_FALSE(v.read("auth", buf, sizeof buf, &len));
  VolatileStore alone(nullptr, "auth");  // no backing: nothing to read
  TEST_ASSERT_FALSE(alone.read("auth", buf, sizeof buf, &len));
}

void test_volatile_writes_stay_in_ram() {
  FakeStore nvs;
  VolatileStore v(&nvs);
  const auto data = bytes(40, 0xA7);
  TEST_ASSERT_TRUE(v.write("net", data.data(), data.size()));
  TEST_ASSERT_EQUAL_UINT(0, nvs.write_attempts());
  TEST_ASSERT_EQUAL_UINT(0, nvs.key_count());

  uint8_t buf[64] = {};
  size_t len = 0;
  TEST_ASSERT_TRUE(v.read("net", buf, sizeof buf, &len));
  TEST_ASSERT_EQUAL_UINT(40, len);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(data.data(), buf, 40);
}

void test_volatile_write_replaces_and_read_reports_the_full_length() {
  VolatileStore v(nullptr);
  const auto a = bytes(30, 1);
  const auto b = bytes(10, 2);
  TEST_ASSERT_TRUE(v.write("mqtt", a.data(), a.size()));
  TEST_ASSERT_TRUE(v.write("mqtt", b.data(), b.size()));
  uint8_t small[4] = {};
  size_t len = 0;
  TEST_ASSERT_TRUE(v.read("mqtt", small, sizeof small, &len));
  TEST_ASSERT_EQUAL_UINT(10, len);  // full size, copy capped at cap
  TEST_ASSERT_EQUAL_HEX8(2, small[3]);
}

void test_volatile_limits_are_enforced_not_overrun() {
  VolatileStore v(nullptr);
  const auto big = bytes(VolatileStore::kMaxBlob + 1);
  TEST_ASSERT_FALSE(v.write("net", big.data(), big.size()));
  const auto ok = bytes(VolatileStore::kMaxBlob);
  TEST_ASSERT_TRUE(v.write("net", ok.data(), ok.size()));
  // One slot per key; a ninth distinct key is refused, old keys still work.
  char key[8];
  size_t accepted = 1;  // "net"
  for (int i = 0; i < 20; ++i) {
    key[0] = 'k';
    key[1] = static_cast<char>('a' + i);
    key[2] = '\0';
    if (v.write(key, ok.data(), 4)) ++accepted;
  }
  TEST_ASSERT_EQUAL_UINT(VolatileStore::kSlots, accepted);
  TEST_ASSERT_TRUE(v.write("net", ok.data(), 4));
  // A hostile key does not overflow the slot.
  const char* longkey = "this-key-is-far-longer-than-any-slot-can-hold";
  TEST_ASSERT_FALSE(v.write(longkey, ok.data(), 4));
  uint8_t buf[8];
  size_t len = 0;
  TEST_ASSERT_FALSE(v.read(longkey, buf, sizeof buf, &len));
}

void test_volatile_erase_clears_ram_and_passes_through() {
  FakeStore nvs;
  nvs.put_raw("net", bytes(5));
  VolatileStore v(&nvs);
  const auto d = bytes(8);
  v.write("net", d.data(), d.size());
  TEST_ASSERT_TRUE(v.erase_all());
  TEST_ASSERT_EQUAL_UINT(1, nvs.erases());
  TEST_ASSERT_EQUAL_UINT(0, nvs.key_count());
  uint8_t buf[8];
  size_t len = 0;
  TEST_ASSERT_FALSE(v.read("net", buf, sizeof buf, &len));
}

void test_volatile_erase_reports_a_failing_backing_store() {
  FakeStore nvs;
  nvs.fail_erase(true);
  VolatileStore v(&nvs);
  TEST_ASSERT_FALSE(v.erase_all());  // the factory reset must not reboot
  VolatileStore alone(nullptr);
  TEST_ASSERT_FALSE(alone.erase_all());
}

// The whole point: a full settings facade over it starts at defaults, takes
// a first-run setup and still leaves the real storage untouched.
void test_facade_over_a_volatile_store_works_from_defaults() {
  FakeStore nvs;
  nvs.put_raw("unit", bytes(12, 0xEE));  // corrupt: the reason for safe mode

  VolatileStore v(&nvs);
  RecordingSink sink;
  Settings s(v, &sink, kCtx);
  const auto report = s.load_all();
  for (const auto& g : report.groups) {
    TEST_ASSERT_EQUAL_INT(static_cast<int>(LoadStatus::Missing),
                          static_cast<int>(g.status));
  }
  TEST_ASSERT_EQUAL_UINT(0, s.net().ssid.size());

  NetPatch p;
  p.ssid = "SafeAP";
  const Result r = s.update(p);
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_TRUE(r.changed);
  TEST_ASSERT_TRUE(s.net().ssid.view() == "SafeAP");
  TEST_ASSERT_EQUAL_UINT(1, sink.count());
  TEST_ASSERT_EQUAL_UINT(0, nvs.write_attempts());
  TEST_ASSERT_TRUE(nvs.has("unit"));  // untouched

  // A factory reset is the way out: it reaches the real storage.
  TEST_ASSERT_TRUE(s.factory_reset());
  TEST_ASSERT_EQUAL_UINT(1, nvs.erases());
  TEST_ASSERT_FALSE(nvs.has("unit"));
}

// A crash loop must not reopen the unauthenticated setup: through the real
// facade, safe mode still sees the admin record and nothing else.
void test_facade_keeps_the_admin_record_and_hides_the_rest() {
  FakeStore nvs;
  {
    Settings normal(nvs, nullptr, kCtx);
    normal.load_all();
    NetPatch n;
    n.ssid = "Home";
    TEST_ASSERT_TRUE(normal.update(n).ok());
    const uint8_t record[] = {1, 2, 3, 4, 5};
    AuthPatch a;
    a.data = record;
    a.len = sizeof record;
    TEST_ASSERT_TRUE(normal.update(a).ok());
  }
  const unsigned writes = nvs.write_attempts();

  VolatileStore v(&nvs, AuthCodec::kKey);
  Settings safe(v, nullptr, kCtx);
  safe.load_all();
  TEST_ASSERT_EQUAL_UINT(5, safe.auth().len);
  TEST_ASSERT_EQUAL_UINT8(3, safe.auth().data[2]);
  TEST_ASSERT_EQUAL_UINT(0, safe.net().ssid.size());
  TEST_ASSERT_EQUAL_UINT(writes, nvs.write_attempts());
}

void run_volatile_store_tests() {
  RUN_TEST(test_the_kept_key_is_read_through_and_the_rest_is_hidden);
  RUN_TEST(test_a_missing_or_failing_kept_key_reads_as_missing);
  RUN_TEST(test_facade_keeps_the_admin_record_and_hides_the_rest);
  RUN_TEST(test_volatile_reads_see_nothing_of_the_backing_store);
  RUN_TEST(test_volatile_writes_stay_in_ram);
  RUN_TEST(test_volatile_write_replaces_and_read_reports_the_full_length);
  RUN_TEST(test_volatile_limits_are_enforced_not_overrun);
  RUN_TEST(test_volatile_erase_clears_ram_and_passes_through);
  RUN_TEST(test_volatile_erase_reports_a_failing_backing_store);
  RUN_TEST(test_facade_over_a_volatile_store_works_from_defaults);
}
