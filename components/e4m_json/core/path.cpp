#include "e4m/json/path.hpp"

#include <cstddef>

namespace e4m::json {
namespace {

struct Step {
  bool ok = false;
  bool is_index = false;
  std::string_view key;
  size_t index = 0;
};

constexpr size_t kMaxIndex = 65535;  // more than any token pool holds

bool printable(char c) {
  return static_cast<unsigned char>(c) > 0x20 &&
         static_cast<unsigned char>(c) < 0x7f;
}

// Consumes one step. A key needs its '.', except as the very first step.
Step next_step(std::string_view& p, bool first) {
  Step s;
  if (p.front() == '[') {
    const size_t close = p.find(']');
    if (close == std::string_view::npos || close == 1) return s;
    size_t n = 0;
    for (const char c : p.substr(1, close - 1)) {
      if (c < '0' || c > '9') return s;
      n = n * 10 + static_cast<size_t>(c - '0');
      if (n > kMaxIndex) return s;
    }
    s.is_index = true;
    s.index = n;
    p.remove_prefix(close + 1);
    s.ok = true;
    return s;
  }
  if (p.front() == '.') {
    p.remove_prefix(1);
  } else if (!first) {
    return s;
  }
  size_t end = 0;
  while (end < p.size() && p[end] != '.' && p[end] != '[') {
    if (p[end] == ']' || !printable(p[end])) return s;
    ++end;
  }
  if (end == 0) return s;
  s.key = p.substr(0, end);
  p.remove_prefix(end);
  s.ok = true;
  return s;
}

}  // namespace

Value find_path(const Value& root, std::string_view path) {
  Value cur = root;
  bool first = true;
  while (!path.empty()) {
    const Step s = next_step(path, first);
    first = false;
    if (!s.ok) return Value();
    cur = s.is_index ? cur.at(s.index) : cur.get(s.key);
    if (!cur.valid()) return Value();
  }
  return cur;
}

bool path_valid(std::string_view path) {
  bool first = true;
  while (!path.empty()) {
    if (!next_step(path, first).ok) return false;
    first = false;
  }
  return true;
}

}  // namespace e4m::json
