#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "e4m/sensors/ports.hpp"

namespace e4m::fakes {

// Scripted I2C bus. Each address is a register file with an auto-increment
// pointer (first written byte selects the register), optionally with command
// responders for command/answer chips (SHT40 style).
class FakeI2c final : public sensors::II2c {
 public:
  using Status = sensors::I2cStatus;

  struct Txn {
    enum class Op : uint8_t { Write, Read, WriteRead };
    Op op;
    uint8_t addr;
    std::vector<uint8_t> out;  // bytes written
    size_t read_len;
    Status status;
  };

  // Device setup.
  void attach(uint8_t addr) { dev(addr).present = true; }
  void detach(uint8_t addr) { dev(addr).present = false; }
  void set_reg(uint8_t addr, uint8_t reg, uint8_t value) {
    dev(addr).regs[reg] = value;
  }
  void set_regs(uint8_t addr, uint8_t first, const uint8_t* data, size_t n) {
    for (size_t i = 0; i < n; ++i) {
      dev(addr).regs[static_cast<uint8_t>(first + i)] = data[i];
    }
  }
  uint8_t reg(uint8_t addr, uint8_t r) const {
    return devs_[addr & 0x7F].regs[r];
  }

  // Writing `cmd` as first byte arms `frame` for the next plain read().
  // A device with responders answers a read without armed frame with NACK.
  void on_command(uint8_t addr, uint8_t cmd, std::vector<uint8_t> frame) {
    dev(addr).responders.push_back({cmd, std::move(frame)});
  }
  // Replaces the answer of an existing responder (for a new measurement).
  void set_command_frame(uint8_t addr, uint8_t cmd,
                         std::vector<uint8_t> frame) {
    for (auto& r : dev(addr).responders) {
      if (r.cmd == cmd) r.frame = std::move(frame);
    }
  }

  // Faults. fail_next: the next `count` transactions on any address.
  // set_fault: every transaction to `addr` until set_fault(addr, Ok).
  void fail_next(Status st, size_t count = 1) {
    fail_status_ = st;
    fail_count_ = count;
  }
  void set_fault(uint8_t addr, Status st) { dev(addr).fault = st; }
  // Fails the transaction with this index (0-based, counted since creation).
  void fail_at(size_t txn_index, Status st) {
    fail_at_active_ = true;
    fail_at_index_ = txn_index;
    fail_at_status_ = st;
  }
  // Next read delivers only `bytes` bytes and reports Short.
  void short_read_next(size_t bytes) {
    short_pending_ = true;
    short_bytes_ = bytes;
  }
  // Next successful read gets buf[index] ^= mask.
  void corrupt_next_read(size_t index, uint8_t mask) {
    corrupt_pending_ = true;
    corrupt_index_ = index;
    corrupt_mask_ = mask;
  }

  // Observation.
  void set_logging(bool on) { logging_ = on; }
  const std::vector<Txn>& log() const { return log_; }
  size_t txn_count() const { return count_; }
  void clear_log() { log_.clear(); }

  Status write(uint8_t addr, const uint8_t* data, size_t len) override {
    const Status st = fault_for(addr);
    const Status res = st != Status::Ok ? st : do_write(addr, data, len);
    record(Txn::Op::Write, addr, data, len, 0, res);
    return res;
  }

  Status read(uint8_t addr, uint8_t* buf, size_t len) override {
    const Status st = fault_for(addr);
    const Status res = st != Status::Ok ? st : do_read(addr, buf, len);
    record(Txn::Op::Read, addr, nullptr, 0, len, res);
    return res;
  }

  Status write_read(uint8_t addr, const uint8_t* wdata, size_t wlen,
                    uint8_t* rbuf, size_t rlen) override {
    Status res = fault_for(addr);
    if (res == Status::Ok) res = do_write(addr, wdata, wlen);
    if (res == Status::Ok) res = do_read(addr, rbuf, rlen);
    record(Txn::Op::WriteRead, addr, wdata, wlen, rlen, res);
    return res;
  }

 private:
  struct Responder {
    uint8_t cmd;
    std::vector<uint8_t> frame;
  };
  struct Device {
    bool present = false;
    Status fault = Status::Ok;
    std::array<uint8_t, 256> regs{};
    uint8_t ptr = 0;
    std::vector<Responder> responders;
    bool armed = false;
    std::vector<uint8_t> armed_frame;
  };

  Device& dev(uint8_t addr) { return devs_[addr & 0x7F]; }

  Status fault_for(uint8_t addr) {
    ++count_;
    if (fail_at_active_ && count_ - 1 == fail_at_index_) {
      fail_at_active_ = false;
      return fail_at_status_;
    }
    if (fail_count_ > 0) {
      --fail_count_;
      return fail_status_;
    }
    const Device& d = devs_[addr & 0x7F];
    if (!d.present) return Status::Nack;
    return d.fault;
  }

  Status do_write(uint8_t addr, const uint8_t* data, size_t len) {
    Device& d = dev(addr);
    if (len == 0) return Status::Ok;
    d.ptr = data[0];
    for (const Responder& r : d.responders) {
      if (r.cmd == data[0]) {
        d.armed = true;
        d.armed_frame = r.frame;
      }
    }
    for (size_t i = 1; i < len; ++i) {
      d.regs[static_cast<uint8_t>(d.ptr + i - 1)] = data[i];
    }
    return Status::Ok;
  }

  Status do_read(uint8_t addr, uint8_t* buf, size_t len) {
    Device& d = dev(addr);
    std::vector<uint8_t> src;
    if (d.armed) {
      src = d.armed_frame;
      d.armed = false;
    } else if (!d.responders.empty()) {
      return Status::Nack;
    } else {
      for (size_t i = 0; i < len; ++i) {
        src.push_back(d.regs[static_cast<uint8_t>(d.ptr + i)]);
      }
      d.ptr = static_cast<uint8_t>(d.ptr + len);
    }
    size_t n = std::min(len, src.size());
    Status res = n < len ? Status::Short : Status::Ok;
    if (short_pending_) {
      short_pending_ = false;
      n = std::min(n, short_bytes_);
      res = Status::Short;
    }
    std::copy(src.begin(), src.begin() + static_cast<std::ptrdiff_t>(n), buf);
    if (corrupt_pending_) {
      corrupt_pending_ = false;
      if (res == Status::Ok && corrupt_index_ < len) {
        buf[corrupt_index_] ^= corrupt_mask_;
      }
    }
    return res;
  }

  void record(Txn::Op op, uint8_t addr, const uint8_t* out, size_t out_len,
              size_t read_len, Status st) {
    if (!logging_) return;
    Txn t{op, addr, {}, read_len, st};
    if (out != nullptr) t.out.assign(out, out + out_len);
    log_.push_back(std::move(t));
  }

  std::array<Device, 128> devs_{};
  std::vector<Txn> log_;
  size_t count_ = 0;
  bool logging_ = true;
  Status fail_status_ = Status::Ok;
  size_t fail_count_ = 0;
  bool fail_at_active_ = false;
  size_t fail_at_index_ = 0;
  Status fail_at_status_ = Status::Ok;
  bool short_pending_ = false;
  size_t short_bytes_ = 0;
  bool corrupt_pending_ = false;
  size_t corrupt_index_ = 0;
  uint8_t corrupt_mask_ = 0;
};

}  // namespace e4m::fakes
