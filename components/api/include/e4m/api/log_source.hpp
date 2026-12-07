#pragma once

#include <cstdint>
#include <string_view>

#include "e4m/api/ports.hpp"

namespace e4m::api {

// Optional lock around the ring (logbus writers run on any task).
struct LogGuard {
  void* ctx = nullptr;
  void (*lock)(void* ctx) = nullptr;
  void (*unlock)(void* ctx) = nullptr;
};

// ILogSource over anything shaped like logbus::Bus: ring().snapshot(since,
// fn) and ring().newest_seq(). Duck typed so api needs no logbus include.
template <class BusT>
class BusLogSource final : public ILogSource {
 public:
  BusLogSource(const BusT& bus, LogGuard guard) : bus_(bus), guard_(guard) {}

  uint32_t newest_seq() const override {
    Held held(guard_);
    return bus_.ring().newest_seq();
  }

  void snapshot(uint32_t since, ILogVisitor& visitor) const override {
    Held held(guard_);
    bus_.ring().snapshot(since, [&visitor](const auto& e) {
      visitor.on_line(LogLine{e.seq, e.t_us, static_cast<LogLevel>(e.level),
                              e.text});
    });
  }

 private:
  struct Held {
    explicit Held(const LogGuard& g) : g_(g) {
      if (g_.lock) g_.lock(g_.ctx);
    }
    ~Held() {
      if (g_.unlock) g_.unlock(g_.ctx);
    }
    const LogGuard& g_;
  };

  const BusT& bus_;
  LogGuard guard_;
};

}  // namespace e4m::api
