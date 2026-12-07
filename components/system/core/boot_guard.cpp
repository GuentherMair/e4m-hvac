#include "e4m/system/boot_guard.hpp"

namespace e4m::system {

namespace {

constexpr uint32_t kMagic = 0xB007C0DEu;

uint32_t mix(uint32_t h, uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    h ^= (v >> (8 * i)) & 0xFFu;
    h *= 16777619u;
  }
  return h;
}

uint32_t checksum(const BootRecord& r) {
  uint32_t h = 2166136261u;
  h = mix(h, r.magic);
  h = mix(h, r.build_id);
  return mix(h, r.failures);
}

void seal(BootRecord& r) { r.check = checksum(r); }

bool trusted(const BootRecord& r, uint32_t build_id) {
  return r.magic == kMagic && r.build_id == build_id &&
         r.check == checksum(r);
}

}  // namespace

BootSupervisor::BootSupervisor(BootRecord& rec, uint32_t build_id)
    : rec_(rec) {
  if (!trusted(rec_, build_id)) {
    rec_.magic = kMagic;
    rec_.build_id = build_id;
    rec_.failures = 0;
  }
  before_ = rec_.failures;
  if (before_ >= kSafeAfterFailures) {
    mode_ = BootMode::Safe;
  } else {
    mode_ = BootMode::Normal;
    rec_.failures = before_ + 1;
  }
  seal(rec_);
}

void BootSupervisor::boot_done(uint64_t now_us) {
  done_ = true;
  done_us_ = now_us;
}

bool BootSupervisor::poll_stable(uint64_t now_us) {
  if (!done_ || reported_) return false;
  if (now_us < done_us_ || now_us - done_us_ < kStableUs) return false;
  reported_ = true;
  if (mode_ == BootMode::Normal) {
    rec_.failures = 0;
    seal(rec_);
  }
  return true;
}

void BootSupervisor::planned_restart() {
  rec_.failures = 0;
  seal(rec_);
}

}  // namespace e4m::system
