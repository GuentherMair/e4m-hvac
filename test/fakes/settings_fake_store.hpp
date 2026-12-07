#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "e4m/settings/ports.hpp"

namespace e4m::fakes {

// In-memory IStore with fault injection. Reads copy min(stored, cap) bytes
// and report the full stored length, like the port documents.
class FakeStore final : public settings::IStore {
 public:
  bool read(const char* key, uint8_t* buf, size_t cap, size_t* len) override {
    ++reads_;
    if (fail_reads_) return false;
    const auto it = data_.find(key);
    if (it == data_.end()) return false;
    const std::vector<uint8_t>& v = it->second;
    const size_t n = v.size() < cap ? v.size() : cap;
    if (n != 0) std::memcpy(buf, v.data(), n);
    *len = v.size();
    return true;
  }

  bool write(const char* key, const uint8_t* data, size_t len) override {
    ++write_attempts_;
    const bool hit = fail_at_ != 0 && write_attempts_ == fail_at_;
    if (hit || fail_all_writes_) {
      if (hit) fail_at_ = 0;
      ++failed_writes_;
      if (torn_on_failure_) data_[key].assign(data, data + len / 2);
      return false;
    }
    data_[key].assign(data, data + len);
    ++writes_;
    return true;
  }

  bool erase_all() override {
    ++erases_;
    if (fail_erase_) return false;
    data_.clear();
    return true;
  }

  // Fault injection. `nth` counts write attempts from now (1 = the next).
  void fail_write_at(unsigned nth) { fail_at_ = write_attempts_ + nth; }
  void fail_all_writes(bool on) { fail_all_writes_ = on; }
  void fail_reads(bool on) { fail_reads_ = on; }
  void fail_erase(bool on) { fail_erase_ = on; }
  // A failed write leaves half of the new bytes behind (a torn write).
  void torn_on_failure(bool on) { torn_on_failure_ = on; }

  // Direct access to the stored bytes (bypasses counters and faults).
  void put_raw(const char* key, const std::vector<uint8_t>& bytes) {
    data_[key] = bytes;
  }
  bool has(const char* key) const { return data_.count(key) != 0; }
  const std::vector<uint8_t>& raw(const char* key) const {
    return data_.at(key);
  }
  bool flip(const char* key, size_t pos, uint8_t mask = 0xFF) {
    const auto it = data_.find(key);
    if (it == data_.end() || pos >= it->second.size()) return false;
    it->second[pos] ^= mask;
    return true;
  }
  void truncate(const char* key, size_t new_len) {
    data_.at(key).resize(new_len);
  }
  void append(const char* key, uint8_t byte) { data_.at(key).push_back(byte); }

  unsigned writes() const { return writes_; }  // successful
  unsigned write_attempts() const { return write_attempts_; }
  unsigned failed_writes() const { return failed_writes_; }
  unsigned erases() const { return erases_; }
  unsigned reads() const { return reads_; }
  size_t key_count() const { return data_.size(); }

 private:
  std::map<std::string, std::vector<uint8_t>> data_;
  unsigned reads_ = 0, writes_ = 0, write_attempts_ = 0, failed_writes_ = 0,
           erases_ = 0, fail_at_ = 0;
  bool fail_all_writes_ = false, fail_reads_ = false, fail_erase_ = false,
       torn_on_failure_ = false;
};

}  // namespace e4m::fakes
