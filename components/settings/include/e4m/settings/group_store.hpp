#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/settings/blob.hpp"
#include "e4m/settings/device_context.hpp"
#include "e4m/settings/ports.hpp"
#include "e4m/settings/result.hpp"

namespace e4m::settings {

// Generic engine for one group; the Codec (UnitCodec is the smallest one)
// supplies types, defaults, validate, apply, (de)serialize, public_view.
// Not thread-safe: single owner, the glue serialises access.
template <class C>
class GroupStore {
 public:
  using Value = typename C::Value;
  using Patch = typename C::Patch;

  GroupStore(IStore& store, IChangeSink* sink, const DeviceContext& ctx)
      : store_(store), sink_(sink), ctx_(ctx), value_(C::defaults(ctx)) {}

  void set_sink(IChangeSink* sink) { sink_ = sink; }

  // Never writes. Anything unusable leaves the defaults in memory; a blob
  // from a newer firmware additionally makes the group read-only.
  LoadStatus load() {
    value_ = C::defaults(ctx_);
    read_only_ = false;

    uint8_t buf[kBlobMax] = {};
    size_t len = 0;
    if (!store_.read(C::kKey, buf, sizeof buf, &len)) {
      return LoadStatus::Missing;
    }
    if (len > sizeof buf) {
      // Cannot verify the CRC; only the version byte is usable.
      if (buf[0] > C::kVersion) return newer();
      return LoadStatus::Oversized;
    }
    const BlobView b = open_blob(buf, len);
    if (b.status != LoadStatus::Ok) return b.status;
    if (b.version == 0) return LoadStatus::BadVersion;
    if (b.version > C::kVersion) return newer();
    Value v = C::defaults(ctx_);
    if (!C::deserialize(b.version, b.payload, b.payload_len, v)) {
      return LoadStatus::BadPayload;
    }
    value_ = v;
    return LoadStatus::Ok;
  }

  const Value& get() const { return value_; }
  bool read_only() const { return read_only_; }

  // Atomic: validation errors, a read-only group or a failed write leave the
  // value and the stored bytes as they were and notify nobody. A patch that
  // yields the current value is Ok but a no-op: no write, no notification.
  Result update(const Patch& patch) {
    Result r;
    if (read_only_) {
      r.status = Status::ReadOnly;
      return r;
    }
    C::validate(value_, patch, r.errors);
    if (!r.errors.empty()) {
      r.status = Status::Invalid;
      return r;
    }
    const Value next = C::apply(value_, patch);
    if (next == value_) return r;
    uint8_t buf[kBlobMax];
    buf[0] = C::kVersion;
    const size_t n = C::serialize(next, buf + 1, sizeof buf - kBlobOverhead);
    const size_t total = n == 0 ? 0 : seal_blob(buf, 1 + n, sizeof buf);
    if (total == 0 || !store_.write(C::kKey, buf, total)) {
      r.status = Status::StoreFailed;
      return r;
    }
    value_ = next;
    r.changed = true;
    if (sink_ != nullptr) sink_->on_changed(C::kGroup);
    return r;
  }

  // After the store was erased (factory reset). Does not notify.
  void reset_to_defaults() {
    value_ = C::defaults(ctx_);
    read_only_ = false;
  }

 private:
  static constexpr size_t kBlobMax = C::kMaxPayload + kBlobOverhead;

  LoadStatus newer() {
    read_only_ = true;
    return LoadStatus::NewerVersion;
  }

  IStore& store_;
  IChangeSink* sink_;
  DeviceContext ctx_;
  Value value_;
  bool read_only_ = false;
};

}  // namespace e4m::settings
