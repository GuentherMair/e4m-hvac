#pragma once

#include <cstddef>
#include <vector>

#include "e4m/settings/ports.hpp"

namespace e4m::fakes {

class RecordingSink final : public settings::IChangeSink {
 public:
  void on_changed(ConfigGroup group) override { calls.push_back(group); }
  size_t count() const { return calls.size(); }
  size_t count(ConfigGroup g) const {
    size_t n = 0;
    for (ConfigGroup c : calls) n += (c == g);
    return n;
  }
  std::vector<ConfigGroup> calls;
};

}  // namespace e4m::fakes
