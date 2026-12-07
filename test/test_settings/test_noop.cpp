#include <unity.h>

#include <cstdint>
#include <vector>

#include "e4m/settings/settings.hpp"
#include "e4m/types.hpp"
#include "settings_fake_sink.hpp"
#include "settings_fake_store.hpp"

using namespace e4m::settings;
using e4m::ConfigGroup;
using e4m::fakes::FakeStore;
using e4m::fakes::RecordingSink;

namespace {

const DeviceContext kNoopCtx{{0x24, 0x0A, 0xC4, 0x0A, 0xF1, 0xB2}};

struct Rig {
  FakeStore store;
  RecordingSink sink;
  Settings s{store, &sink, kNoopCtx};
  Rig() { s.load_all(); }
};

int st(Status x) { return static_cast<int>(x); }

// Asserts: ok, unchanged, and not a single write or notification since
// `writes`/`calls` were sampled.
void expect_noop(const Result& r, const Rig& rig, unsigned writes,
                 size_t calls) {
  TEST_ASSERT_TRUE(r.ok());
  TEST_ASSERT_FALSE(r.changed);
  TEST_ASSERT_EQUAL_UINT(writes, rig.store.write_attempts());
  TEST_ASSERT_EQUAL_UINT(calls, rig.sink.count());
}

}  // namespace

static void test_changed_patch_writes_once_and_notifies_once() {
  Rig r;
  UnitPatch p;
  p.min_c = 18;
  const Result res = r.s.update(p);
  TEST_ASSERT_TRUE(res.ok());
  TEST_ASSERT_TRUE(res.changed);
  TEST_ASSERT_EQUAL_UINT(1, r.store.write_attempts());
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count());
}

static void test_repeating_a_patch_is_a_noop() {
  Rig r;
  UnitPatch p;
  p.min_c = 18;
  p.max_c = 27;
  p.step = 0.5f;
  TEST_ASSERT_TRUE(r.s.update(p).changed);
  const std::vector<uint8_t> stored = r.store.raw("unit");
  expect_noop(r.s.update(p), r, 1, 1);
  TEST_ASSERT_TRUE(r.store.raw("unit") == stored);
  TEST_ASSERT_EQUAL_UINT8(18, r.s.unit().min_c);
}

static void test_empty_patch_is_a_noop() {
  Rig r;
  expect_noop(r.s.update(UnitPatch{}), r, 0, 0);
  expect_noop(r.s.update(NetPatch{}), r, 0, 0);
  expect_noop(r.s.update(MqttPatch{}), r, 0, 0);
  expect_noop(r.s.update(EnvPatch{}), r, 0, 0);
}

static void test_patch_equal_to_defaults_on_a_fresh_store_is_a_noop() {
  Rig r;
  UnitPatch p;
  p.min_c = 16;
  p.max_c = 31;
  p.remote_temp_timeout_s = 300;
  expect_noop(r.s.update(p), r, 0, 0);
  TEST_ASSERT_EQUAL_UINT(0, r.store.key_count());
}

static void test_one_changed_field_in_a_multi_field_patch_writes_once() {
  Rig r;
  UnitPatch first;
  first.min_c = 18;
  first.max_c = 27;
  first.led_enabled = false;
  TEST_ASSERT_TRUE(r.s.update(first).changed);

  UnitPatch again = first;  // same values ...
  again.max_c = 28;         // ... except one
  const Result res = r.s.update(again);
  TEST_ASSERT_TRUE(res.ok());
  TEST_ASSERT_TRUE(res.changed);
  TEST_ASSERT_EQUAL_UINT(2, r.store.write_attempts());
  TEST_ASSERT_EQUAL_UINT(2, r.sink.count());
  TEST_ASSERT_EQUAL_UINT8(28, r.s.unit().max_c);
  TEST_ASSERT_EQUAL_UINT8(18, r.s.unit().min_c);
  TEST_ASSERT_FALSE(r.s.unit().led_enabled);
}

static void test_noop_only_notifies_the_group_that_changed() {
  Rig r;
  NetPatch n;
  n.ssid = "home";
  UnitPatch u;
  u.min_c = 18;
  TEST_ASSERT_TRUE(r.s.update(n).changed);
  TEST_ASSERT_TRUE(r.s.update(u).changed);
  expect_noop(r.s.update(n), r, 2, 2);
  expect_noop(r.s.update(u), r, 2, 2);
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count(ConfigGroup::Net));
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count(ConfigGroup::Unit));
}

static void test_net_secret_same_value_is_a_noop() {
  Rig r;
  NetPatch set;
  set.psk = "correct horse";
  TEST_ASSERT_TRUE(r.s.update(set).changed);
  expect_noop(r.s.update(set), r, 1, 1);  // same secret again

  NetPatch other;
  other.psk = "correct horsf";  // one character different
  TEST_ASSERT_TRUE(r.s.update(other).changed);
  TEST_ASSERT_EQUAL_STRING("correct horsf", r.s.net().psk.c_str());
  TEST_ASSERT_EQUAL_UINT(2, r.store.write_attempts());
  TEST_ASSERT_EQUAL_UINT(2, r.sink.count());
}

static void test_net_clear_flag_on_an_empty_secret_is_a_noop() {
  Rig r;
  NetPatch clear;
  clear.clear_psk = true;
  expect_noop(r.s.update(clear), r, 0, 0);
  NetPatch empty;
  empty.psk = "";
  expect_noop(r.s.update(empty), r, 0, 0);

  NetPatch set;
  set.psk = "correct horse";
  TEST_ASSERT_TRUE(r.s.update(set).changed);
  const Result res = r.s.update(clear);  // now it does something
  TEST_ASSERT_TRUE(res.changed);
  TEST_ASSERT_TRUE(r.s.net().psk.empty());
  TEST_ASSERT_EQUAL_UINT(2, r.store.write_attempts());
  expect_noop(r.s.update(clear), r, 2, 2);  // and once more: nothing left
}

static void test_mqtt_password_same_value_and_clear_follow_the_same_rules() {
  Rig r;
  MqttPatch set;
  set.host = "broker.local";
  set.password = "mq-secret";
  TEST_ASSERT_TRUE(r.s.update(set).changed);
  expect_noop(r.s.update(set), r, 1, 1);

  MqttPatch keep;  // password absent = keep
  keep.host = "broker.local";
  expect_noop(r.s.update(keep), r, 1, 1);

  MqttPatch clear;
  clear.clear_password = true;
  TEST_ASSERT_TRUE(r.s.update(clear).changed);
  expect_noop(r.s.update(clear), r, 2, 2);
}

static void test_env_value_that_normalises_to_the_stored_one_is_a_noop() {
  Rig r;
  EnvPatch p;
  p.temp_offset_c = 0.3f;
  TEST_ASSERT_TRUE(r.s.update(p).changed);
  p.temp_offset_c = 0.30001f;  // within the grid tolerance, same tenth
  expect_noop(r.s.update(p), r, 1, 1);
}

static void test_auth_record_same_bytes_is_a_noop() {
  Rig r;
  const uint8_t a[] = {1, 2, 3, 4, 5, 6, 7, 8};
  uint8_t b[] = {1, 2, 3, 4, 5, 6, 7, 9};
  TEST_ASSERT_TRUE(r.s.update(AuthPatch{a, sizeof a}).changed);
  expect_noop(r.s.update(AuthPatch{a, sizeof a}), r, 1, 1);
  TEST_ASSERT_TRUE(r.s.update(AuthPatch{b, sizeof b}).changed);
  TEST_ASSERT_EQUAL_UINT(2, r.sink.count(ConfigGroup::Auth));
}

static void test_failure_paths_are_unchanged_and_report_not_changed() {
  Rig r;
  UnitPatch p;
  p.min_c = 18;
  TEST_ASSERT_TRUE(r.s.update(p).changed);

  // Invalid wins over "same": one equal field, one bad field.
  UnitPatch bad = p;
  bad.remote_temp_timeout_s = 5;
  Result res = r.s.update(bad);
  TEST_ASSERT_EQUAL_INT(st(Status::Invalid), st(res.status));
  TEST_ASSERT_FALSE(res.changed);
  TEST_ASSERT_EQUAL_UINT(1, res.errors.size());

  r.store.fail_write_at(1);
  UnitPatch next;
  next.min_c = 20;
  res = r.s.update(next);
  TEST_ASSERT_EQUAL_INT(st(Status::StoreFailed), st(res.status));
  TEST_ASSERT_FALSE(res.changed);
  TEST_ASSERT_EQUAL_UINT8(18, r.s.unit().min_c);
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count());

  // A failed write does not turn a later identical patch into a no-op.
  res = r.s.update(next);
  TEST_ASSERT_TRUE(res.ok() && res.changed);
  TEST_ASSERT_EQUAL_UINT(2, r.sink.count());
}

static void test_read_only_group_reports_not_changed() {
  FakeStore store;
  RecordingSink sink;
  std::vector<uint8_t> future = {2, 1, 2, 3, 4, 0, 0, 0, 0};
  seal_blob(future.data(), 5, future.size());
  store.put_raw("unit", future);
  Settings s(store, &sink, kNoopCtx);
  s.load_all();
  UnitPatch p;
  p.min_c = 18;
  const Result res = s.update(p);
  TEST_ASSERT_EQUAL_INT(st(Status::ReadOnly), st(res.status));
  TEST_ASSERT_FALSE(res.changed);
  TEST_ASSERT_EQUAL_UINT(0, store.write_attempts());
}

void run_noop_tests() {
  RUN_TEST(test_changed_patch_writes_once_and_notifies_once);
  RUN_TEST(test_repeating_a_patch_is_a_noop);
  RUN_TEST(test_empty_patch_is_a_noop);
  RUN_TEST(test_patch_equal_to_defaults_on_a_fresh_store_is_a_noop);
  RUN_TEST(test_one_changed_field_in_a_multi_field_patch_writes_once);
  RUN_TEST(test_noop_only_notifies_the_group_that_changed);
  RUN_TEST(test_net_secret_same_value_is_a_noop);
  RUN_TEST(test_net_clear_flag_on_an_empty_secret_is_a_noop);
  RUN_TEST(test_mqtt_password_same_value_and_clear_follow_the_same_rules);
  RUN_TEST(test_env_value_that_normalises_to_the_stored_one_is_a_noop);
  RUN_TEST(test_auth_record_same_bytes_is_a_noop);
  RUN_TEST(test_failure_paths_are_unchanged_and_report_not_changed);
  RUN_TEST(test_read_only_group_reports_not_changed);
}
