#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace e4m::logbus {

// Lower value is more severe: a line passes a filter when level <= minimum.
enum class Level : uint8_t { Error = 0, Warn = 1, Info = 2, Debug = 3 };

inline constexpr std::size_t kMaxLineChars = 160;
inline constexpr std::size_t kDefaultLogBytes = 8192;

struct Entry {
  uint32_t seq;
  uint64_t t_us;
  Level level;
  std::string_view text;
};

// Sinks run on the caller's task; they must not call Bus::log.
class ILogSink {
 public:
  virtual void on_line(const Entry& entry) = 0;
  virtual ~ILogSink() = default;
};

}  // namespace e4m::logbus
