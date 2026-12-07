#pragma once

#include <string>
#include <vector>

#include "e4m/system/ports.hpp"

namespace e4m::fakes {

// One thread of control taking locks of a fixed hierarchy: acquiring a lock
// whose rank is not above every lock already held is an inversion (two
// threads doing opposite orders would deadlock).
class LockGraph {
 public:
  void acquire(int rank, const char* name) {
    if (!held_.empty() && held_.back() >= rank) {
      violations.push_back(std::string("took ") + name + " while holding " +
                           "rank " + std::to_string(held_.back()));
    }
    held_.push_back(rank);
  }
  void release(int rank) {
    for (size_t i = held_.size(); i-- > 0;) {
      if (held_[i] == rank) {
        held_.erase(held_.begin() + static_cast<long>(i));
        return;
      }
    }
  }
  bool holds(int rank) const {
    for (int r : held_) {
      if (r == rank) return true;
    }
    return false;
  }

  std::vector<std::string> violations;

 private:
  std::vector<int> held_;
};

class RankedLock final : public system::ILock {
 public:
  RankedLock(LockGraph& g, int rank, const char* name)
      : g_(g), rank_(rank), name_(name) {}
  void lock() override { g_.acquire(rank_, name_); }
  void unlock() override { g_.release(rank_); }
  bool held() const { return g_.holds(rank_); }

 private:
  LockGraph& g_;
  int rank_;
  const char* name_;
};

}  // namespace e4m::fakes
