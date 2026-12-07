#include <unity.h>

#include <cstdint>
#include <vector>

#include "e4m/settings/blob.hpp"
#include "e4m/settings/group_store.hpp"
#include "e4m/settings/group_unit.hpp"
#include "e4m/types.hpp"
#include "settings_fake_sink.hpp"
#include "settings_fake_store.hpp"

using namespace e4m::settings;
using e4m::ConfigGroup;
using e4m::fakes::FakeStore;
using e4m::fakes::RecordingSink;

namespace {

using Store = GroupStore<UnitCodec>;

constexpr const char* kKey = "unit";

struct Rig {
  FakeStore store;
  RecordingSink sink;
  Store group{store, &sink, DeviceContext{}};

  // A second engine over the same bytes, as after a reboot.
  Store reboot() { return Store(store, &sink, DeviceContext{}); }
};

UnitPatch patch_min_max(int min_c, int max_c) {
  UnitPatch p;
  p.min_c = min_c;
  p.max_c = max_c;
  return p;
}

std::vector<uint8_t> sealed(uint8_t version,
                            const std::vector<uint8_t>& payload) {
  std::vector<uint8_t> b(1 + payload.size() + 4);
  b[0] = version;
  for (size_t i = 0; i < payload.size(); ++i) b[1 + i] = payload[i];
  seal_blob(b.data(), 1 + payload.size(), b.size());
  return b;
}

int st(LoadStatus s) { return static_cast<int>(s); }
int st(Status s) { return static_cast<int>(s); }

}  // namespace

static void test_fresh_store_loads_defaults_without_writing() {
  Rig r;
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::Missing), st(r.group.load()));
  TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
  TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());
  TEST_ASSERT_FALSE(r.group.read_only());
}

static void test_failing_read_is_treated_as_missing() {
  Rig r;
  r.store.fail_reads(true);
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::Missing), st(r.group.load()));
  TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
}

static void test_update_persists_notifies_once_and_round_trips() {
  Rig r;
  r.group.load();
  const Result res = r.group.update(patch_min_max(18, 27));
  TEST_ASSERT_TRUE(res.ok());
  TEST_ASSERT_EQUAL_UINT8(18, r.group.get().min_c);
  TEST_ASSERT_EQUAL_UINT8(27, r.group.get().max_c);
  TEST_ASSERT_EQUAL_UINT(1, r.store.writes());
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(ConfigGroup::Unit),
                        static_cast<int>(r.sink.calls[0]));

  Store again = r.reboot();
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::Ok), st(again.load()));
  TEST_ASSERT_TRUE(again.get() == r.group.get());
  TEST_ASSERT_EQUAL_UINT(1, r.store.writes());  // loading never writes
}

static void test_stored_bytes_are_version_payload_crc() {
  Rig r;
  r.group.load();
  UnitPatch p;
  p.min_c = 18;
  TEST_ASSERT_TRUE(r.group.update(p).ok());
  const std::vector<uint8_t> golden = {1,    0,    18,   31, 0,
                                       1,    1,    0x2C, 0x01,
                                       0x2E, 0x6B, 0xFB, 0x04};
  TEST_ASSERT_TRUE(r.store.raw(kKey) == golden);
}

static void test_invalid_patch_changes_nothing() {
  Rig r;
  r.group.load();
  TEST_ASSERT_TRUE(r.group.update(patch_min_max(18, 27)).ok());
  const UnitSettings before = r.group.get();
  const auto stored = r.store.raw(kKey);
  const size_t calls = r.sink.count();

  UnitPatch bad;
  bad.min_c = 20;                    // valid on its own
  bad.remote_temp_timeout_s = 5;     // invalid
  bad.step = 0.3f;                   // invalid
  const Result res = r.group.update(bad);
  TEST_ASSERT_EQUAL_INT(st(Status::Invalid), st(res.status));
  TEST_ASSERT_EQUAL_UINT(2, res.errors.size());
  TEST_ASSERT_TRUE(res.errors.has("remote_temp_timeout_s", ErrorCode::Range));
  TEST_ASSERT_TRUE(res.errors.has("step", ErrorCode::Range));
  TEST_ASSERT_TRUE(r.group.get() == before);
  TEST_ASSERT_TRUE(r.store.raw(kKey) == stored);
  TEST_ASSERT_EQUAL_UINT(1, r.store.writes());
  TEST_ASSERT_EQUAL_UINT(calls, r.sink.count());
}

static void test_write_failure_keeps_previous_value_and_reports() {
  Rig r;
  r.group.load();
  TEST_ASSERT_TRUE(r.group.update(patch_min_max(18, 27)).ok());
  const UnitSettings before = r.group.get();
  const auto stored = r.store.raw(kKey);

  r.store.fail_write_at(1);
  const Result res = r.group.update(patch_min_max(20, 22));
  TEST_ASSERT_EQUAL_INT(st(Status::StoreFailed), st(res.status));
  TEST_ASSERT_TRUE(r.group.get() == before);
  TEST_ASSERT_TRUE(r.store.raw(kKey) == stored);
  TEST_ASSERT_EQUAL_UINT(1, r.sink.count());  // only the first update

  TEST_ASSERT_TRUE(r.group.update(patch_min_max(20, 22)).ok());  // retry works
  TEST_ASSERT_EQUAL_UINT8(20, r.group.get().min_c);
  TEST_ASSERT_EQUAL_UINT(2, r.sink.count());
}

static void test_torn_write_is_detected_on_next_boot_and_memory_stays_valid() {
  Rig r;
  r.group.load();
  r.store.torn_on_failure(true);
  r.store.fail_write_at(1);
  TEST_ASSERT_EQUAL_INT(st(Status::StoreFailed),
                        st(r.group.update(patch_min_max(18, 27)).status));
  TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
  Store again = r.reboot();
  TEST_ASSERT_TRUE(is_fault(again.load()));
  TEST_ASSERT_TRUE(again.get() == UnitCodec::defaults(DeviceContext{}));
}

static void test_crc_corruption_at_every_byte_falls_back_to_defaults() {
  Rig base;
  base.group.load();
  TEST_ASSERT_TRUE(base.group.update(patch_min_max(20, 25)).ok());
  const std::vector<uint8_t> good = base.store.raw(kKey);

  for (size_t pos = 0; pos < good.size(); ++pos) {
    for (uint8_t mask : {uint8_t{0x01}, uint8_t{0x80}, uint8_t{0xFF}}) {
      Rig r;
      r.store.put_raw(kKey, good);
      TEST_ASSERT_TRUE(r.store.flip(kKey, pos, mask));
      const auto corrupt = r.store.raw(kKey);
      TEST_ASSERT_EQUAL_INT(st(LoadStatus::BadCrc), st(r.group.load()));
      TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
      TEST_ASSERT_FALSE(r.group.read_only());
      TEST_ASSERT_TRUE(r.store.raw(kKey) == corrupt);  // load never rewrites
      TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());
    }
  }
}

static void test_damaged_lengths_fall_back_to_defaults() {
  Rig base;
  base.group.load();
  TEST_ASSERT_TRUE(base.group.update(patch_min_max(20, 25)).ok());
  const std::vector<uint8_t> good = base.store.raw(kKey);

  for (size_t keep = 0; keep < good.size(); ++keep) {
    Rig r;
    r.store.put_raw(kKey, good);
    r.store.truncate(kKey, keep);
    TEST_ASSERT_TRUE(is_fault(r.group.load()));
    TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
  }
  // One byte too many no longer fits the engine's buffer.
  Rig ext;
  ext.store.put_raw(kKey, good);
  ext.store.append(kKey, 0);
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::Oversized), st(ext.group.load()));
  TEST_ASSERT_TRUE(ext.group.get() == UnitCodec::defaults(DeviceContext{}));
}

static void test_oversized_blob_is_rejected() {
  Rig r;
  r.store.put_raw(kKey, std::vector<uint8_t>(4096, 1));
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::Oversized), st(r.group.load()));
  TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
  TEST_ASSERT_FALSE(r.group.read_only());
}

static void test_newer_version_is_left_untouched_and_group_is_read_only() {
  Rig r;
  const auto future = sealed(2, {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9});
  r.store.put_raw(kKey, future);
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::NewerVersion), st(r.group.load()));
  TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
  TEST_ASSERT_TRUE(r.group.read_only());

  const Result res = r.group.update(patch_min_max(18, 27));
  TEST_ASSERT_EQUAL_INT(st(Status::ReadOnly), st(res.status));
  TEST_ASSERT_TRUE(r.store.raw(kKey) == future);
  TEST_ASSERT_EQUAL_UINT(0, r.store.write_attempts());
  TEST_ASSERT_EQUAL_UINT(0, r.sink.count());
  TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
}

static void test_newer_version_larger_than_our_buffer_is_still_protected() {
  Rig r;
  std::vector<uint8_t> big(4096, 0x55);
  big[0] = 2;
  r.store.put_raw(kKey, big);
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::NewerVersion), st(r.group.load()));
  TEST_ASSERT_TRUE(r.group.read_only());
  TEST_ASSERT_EQUAL_INT(st(Status::ReadOnly),
                        st(r.group.update(patch_min_max(18, 27)).status));
}

static void test_flipped_version_byte_is_corruption_not_a_newer_schema() {
  Rig base;
  base.group.load();
  TEST_ASSERT_TRUE(base.group.update(patch_min_max(20, 25)).ok());
  Rig r;
  r.store.put_raw(kKey, base.store.raw(kKey));
  r.store.flip(kKey, 0, 0x03);  // version 1 -> 2, CRC now wrong
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::BadCrc), st(r.group.load()));
  TEST_ASSERT_FALSE(r.group.read_only());
  TEST_ASSERT_TRUE(r.group.update(patch_min_max(18, 27)).ok());  // recoverable
}

static void test_version_zero_is_bad_not_newer() {
  Rig r;
  r.store.put_raw(kKey, sealed(0, {0, 16, 31, 0, 1, 1, 0x2C, 0x01}));
  TEST_ASSERT_EQUAL_INT(st(LoadStatus::BadVersion), st(r.group.load()));
  TEST_ASSERT_FALSE(r.group.read_only());
}

static void test_stored_values_are_validated_on_load() {
  // Sealed with a valid CRC, so only the value rules can reject them.
  const std::vector<std::vector<uint8_t>> bad_payloads = {
      {0, 25, 20, 0, 1, 1, 0x2C, 0x01},  // min > max
      {0, 10, 31, 0, 1, 1, 0x2C, 0x01},  // below 16
      {0, 16, 40, 0, 1, 1, 0x2C, 0x01},  // above 31
      {0, 16, 31, 2, 1, 1, 0x2C, 0x01},  // unknown step
      {0, 16, 31, 0, 2, 1, 0x2C, 0x01},  // bool out of domain
      {0, 16, 31, 0, 1, 1, 0x05, 0x00},  // timeout below 30
      {0, 16, 31, 0, 1, 1, 0x2C},        // short
      {},
  };
  for (const auto& p : bad_payloads) {
    Rig r;
    r.store.put_raw(kKey, sealed(1, p));
    TEST_ASSERT_EQUAL_INT(st(LoadStatus::BadPayload), st(r.group.load()));
    TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
    TEST_ASSERT_FALSE(r.group.read_only());
  }
}

static void test_payload_with_trailing_bytes_is_rejected() {
  Rig r;
  // Fits the buffer only if the payload is shorter than the maximum.
  r.store.put_raw(kKey, sealed(1, {0, 16, 31, 0, 1, 1, 0x2C, 0x01, 0x00}));
  TEST_ASSERT_TRUE(is_fault(r.group.load()));
  TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
}

static void test_missing_sink_is_allowed() {
  FakeStore store;
  Store g(store, nullptr, DeviceContext{});
  g.load();
  TEST_ASSERT_TRUE(g.update(patch_min_max(18, 27)).ok());
}

static void test_reset_to_defaults_clears_read_only() {
  Rig r;
  r.store.put_raw(kKey, sealed(2, {1, 2, 3}));
  r.group.load();
  TEST_ASSERT_TRUE(r.group.read_only());
  r.group.reset_to_defaults();
  TEST_ASSERT_FALSE(r.group.read_only());
  TEST_ASSERT_TRUE(r.group.get() == UnitCodec::defaults(DeviceContext{}));
}

void run_engine_tests() {
  RUN_TEST(test_fresh_store_loads_defaults_without_writing);
  RUN_TEST(test_failing_read_is_treated_as_missing);
  RUN_TEST(test_update_persists_notifies_once_and_round_trips);
  RUN_TEST(test_stored_bytes_are_version_payload_crc);
  RUN_TEST(test_invalid_patch_changes_nothing);
  RUN_TEST(test_write_failure_keeps_previous_value_and_reports);
  RUN_TEST(test_torn_write_is_detected_on_next_boot_and_memory_stays_valid);
  RUN_TEST(test_crc_corruption_at_every_byte_falls_back_to_defaults);
  RUN_TEST(test_damaged_lengths_fall_back_to_defaults);
  RUN_TEST(test_oversized_blob_is_rejected);
  RUN_TEST(test_newer_version_is_left_untouched_and_group_is_read_only);
  RUN_TEST(test_newer_version_larger_than_our_buffer_is_still_protected);
  RUN_TEST(test_flipped_version_byte_is_corruption_not_a_newer_schema);
  RUN_TEST(test_version_zero_is_bad_not_newer);
  RUN_TEST(test_stored_values_are_validated_on_load);
  RUN_TEST(test_payload_with_trailing_bytes_is_rejected);
  RUN_TEST(test_missing_sink_is_allowed);
  RUN_TEST(test_reset_to_defaults_clears_read_only);
}
