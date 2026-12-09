#pragma once

#include <atomic>

namespace e4m::outdoor {

// Whether the poller task exists. It is created only while the REST source
// is wanted and ends itself otherwise, so its stack is not held for nothing.
// The wake token (a semaphore the config handler gives before asking) closes
// the race between a late config change and the task's exit.
class Lifecycle {
 public:
  // A config change arrived and the token is given. True: create the task.
  bool want_task() { return !alive_.exchange(true); }

  void create_failed() { alive_.store(false); }

  // The task has nothing to poll. `take_token` returns whether a change
  // slipped in since the last config load. True: exit now.
  template <class TakeToken>
  bool retire(TakeToken take_token) {
    alive_.store(false);
    if (!take_token()) return true;
    // False: nobody replaced us, keep running and reload the config.
    return alive_.exchange(true);
  }

 private:
  std::atomic<bool> alive_{false};
};

}  // namespace e4m::outdoor
