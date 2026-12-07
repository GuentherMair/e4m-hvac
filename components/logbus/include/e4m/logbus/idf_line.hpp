#pragma once

#include <cstddef>
#include <string_view>

#include "e4m/logbus/entry.hpp"

namespace e4m::logbus {

struct IdfLine {
  Level level = Level::Info;
  std::string_view text;  // points into the buffer given to parse_idf_line
};

// Cleans one esp_log line ("E (1234) tag: text\n", colours or not) in place:
// drops ANSI escapes, trailing newlines and the "X (ms) " prefix, maps the
// level letter and turns control characters into spaces. No prefix: Info.
IdfLine parse_idf_line(char* buf, std::size_t len);

}  // namespace e4m::logbus
