#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "e4m/ota/ports.hpp"

namespace e4m::fakes {

// In-memory IOtaWriter with fault injection. Every call is counted so tests
// can prove "no write after failure" and "boot slot only after end()".
class OtaFakeWriter final : public ota::IOtaWriter {
 public:
  explicit OtaFakeWriter(size_t slot = 64 * 1024) : slot_(slot) {}

  // Fault injection. Call numbers are 1-based, 0 = never fail.
  bool fail_begin = false;
  unsigned fail_write_on_call = 0;
  bool fail_end = false;

  // Observations.
  unsigned begin_calls = 0;
  unsigned write_calls = 0;
  unsigned end_calls = 0;
  unsigned abort_calls = 0;
  size_t begin_total = 0;
  std::vector<uint8_t> data;
  std::vector<size_t> write_sizes;
  bool open = false;
  bool boot_selected = false;

  bool begin(size_t total_size) override {
    ++begin_calls;
    begin_total = total_size;
    if (fail_begin) return false;
    open = true;
    return true;
  }

  bool write(const uint8_t* p, size_t len) override {
    ++write_calls;
    if (!open) return false;
    if (fail_write_on_call != 0 && write_calls == fail_write_on_call) {
      return false;
    }
    data.insert(data.end(), p, p + len);
    write_sizes.push_back(len);
    return true;
  }

  bool end() override {
    ++end_calls;
    open = false;
    if (fail_end) return false;
    boot_selected = true;
    return true;
  }

  void abort() override {
    ++abort_calls;
    open = false;
  }

  size_t slot_size() const override { return slot_; }

 private:
  size_t slot_;
};

// Records every state update.
class OtaFakeSink final : public ota::IOtaStateSink {
 public:
  struct Update {
    OtaState state;
    uint8_t percent;
  };

  void on_ota_state(OtaState state, uint8_t percent) override {
    updates.push_back({state, percent});
  }

  size_t count(OtaState s) const {
    size_t n = 0;
    for (const Update& u : updates) n += (u.state == s) ? 1u : 0u;
    return n;
  }

  std::vector<Update> updates;
};

}  // namespace e4m::fakes
