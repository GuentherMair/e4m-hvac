#pragma once

#include <cstdint>

namespace e4m::system {

enum class BootMode : uint8_t { Normal, Safe };

// Kept by the glue in RTC_NOINIT memory: it survives software resets,
// panics and watchdogs, and is garbage after a power-on (then it fails the
// check and counts as fresh).
struct BootRecord {
  uint32_t magic;
  uint32_t build_id;  // another image starts from zero failures
  uint32_t failures;  // consecutive boots that never proved themselves
  uint32_t check;
};

// Boot-loop breaker. Every boot counts as a failure until it has been up
// kStableUs after BootDone. After kSafeAfterFailures failed boots the next
// one is Safe (only what is needed to reach setup, OTA and the button).
// Safe mode is sticky: it ends with a power cycle (RTC memory is lost), a
// new image, or a planned restart (factory reset, reboot request).
class BootSupervisor {
 public:
  static constexpr uint32_t kSafeAfterFailures = 3;
  static constexpr uint64_t kStableUs = 30'000'000;

  // `rec` must outlive the supervisor. Decides the mode and counts this boot.
  BootSupervisor(BootRecord& rec, uint32_t build_id);

  BootMode mode() const { return mode_; }
  // Failed boots in a row before this one.
  uint32_t failures_before() const { return before_; }

  // BootDone reached: starts the stability window.
  void boot_done(uint64_t now_us);
  // True exactly once, when the window has elapsed. Clears the counter on a
  // Normal boot; a Safe boot proves nothing about the image.
  bool poll_stable(uint64_t now_us);
  // A reboot the firmware asked for itself is not a crash.
  void planned_restart();

 private:
  BootRecord& rec_;
  BootMode mode_ = BootMode::Normal;
  uint32_t before_ = 0;
  bool done_ = false;
  bool reported_ = false;
  uint64_t done_us_ = 0;
};

}  // namespace e4m::system
