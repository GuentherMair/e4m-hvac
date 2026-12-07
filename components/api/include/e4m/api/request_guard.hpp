#pragma once

#include <cstddef>
#include <cstdint>

// ENGINE: time budgets that keep one slow peer from holding the single httpd
// task. Pure: callers pass the time (IClock, microseconds). Differences are
// unsigned and a clock that steps back counts as zero elapsed.
namespace e4m::api {

constexpr uint64_t kRequestBudgetUs = 5'000'000;  // whole request, no OTA
constexpr uint64_t kBodyBudgetUs = 3'000'000;     // reading a JSON body
constexpr uint64_t kPublicBodyBudgetUs = 1'000'000;  // ... without a session
constexpr uint64_t kRequestStaleUs = 3'000'000;   // idle gap: a new request
constexpr uint64_t kCloseDrainUs = 300'000;       // unread body after a reply
constexpr size_t kSendSliceBytes = 1024;          // one reply write
constexpr uint64_t kRecvWaitUs = 2'000'000;       // one stalled read
// OTA: the body may take minutes but must keep moving.
constexpr uint64_t kOtaWindowUs = 5'000'000;
constexpr size_t kOtaWindowMinBytes = 4096;

constexpr uint64_t elapsed_us(uint64_t now, uint64_t then) {
  return now > then ? now - then : 0;
}

// Receive timeout for the next read under a deadline with `left_us` to go.
// Never 0: a socket takes that as "wait forever".
constexpr uint64_t recv_wait_us(uint64_t left_us) {
  if (left_us > kRecvWaitUs) return kRecvWaitUs;
  return left_us < 10'000 ? 10'000 : left_us;
}

constexpr size_t send_slice(size_t remaining) {
  return remaining < kSendSliceBytes ? remaining : kSendSliceBytes;
}

// One total time limit.
class Deadline {
 public:
  void start(uint64_t now_us, uint64_t budget_us) {
    start_ = now_us;
    budget_ = budget_us;
  }
  bool expired(uint64_t now_us) const { return left_us(now_us) == 0; }
  uint64_t left_us(uint64_t now_us) const {
    const uint64_t used = elapsed_us(now_us, start_);
    return used < budget_ ? budget_ - used : 0;
  }

 private:
  uint64_t start_ = 0;
  uint64_t budget_ = 0;
};

// Minimum progress per window: a stalled or dripping upload is cut after at
// most one window, however many single bytes arrive in between.
class RateGuard {
 public:
  void start(uint64_t now_us) {
    window_start_ = now_us;
    bytes_ = 0;
  }
  void add(size_t n) { bytes_ += n; }
  // Call after every read or timeout. False: too slow, give up.
  bool ok(uint64_t now_us);

 private:
  uint64_t window_start_ = 0;
  size_t bytes_ = 0;
};

// The request the httpd task is serving. Single owner, no locking: the glue
// serialises the calls (httpd task I/O hooks and the watchdog timer).
class RequestWatch {
 public:
  // Every socket read or write of the httpd task. The first one after
  // finished() (or on another socket, or after a long idle gap) starts the
  // budget of a new request.
  void activity(int fd, uint64_t now_us);
  // The handler returned: nothing is in flight until the next activity.
  void finished() { active_ = false; }
  // httpd accepted a session on fd. A socket number is reused at once, and a
  // request cut before its handler ran never calls finished(): forget it.
  void opened(int fd) {
    if (fd == fd_) active_ = false;
    if (fd == closing_fd_) closing_fd_ = -1;
  }
  // A final reply went out and the socket will close. httpd still reads the
  // rest of the declared body away first (after finished(), as a "new"
  // request): that drain gets kCloseDrainUs, not a whole budget.
  void closing(int fd, uint64_t now_us) {
    closing_fd_ = fd;
    closing_at_ = now_us;
  }
  // The OTA body is paced by RateGuard instead of the request budget.
  void set_exempt(bool on) { exempt_ = on; }

  // The I/O hook asks before every read and write.
  bool over_budget(int fd, uint64_t now_us) const;
  // Watchdog tick: the socket to shut down, once per request, else -1.
  int overdue(uint64_t now_us);

 private:
  bool active_ = false;
  bool exempt_ = false;
  bool fired_ = false;
  int fd_ = -1;
  uint64_t start_ = 0;
  uint64_t last_ = 0;
  int closing_fd_ = -1;
  uint64_t closing_at_ = 0;
};

}  // namespace e4m::api
