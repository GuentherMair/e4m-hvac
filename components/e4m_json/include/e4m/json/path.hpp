#pragma once

#include <string_view>

#include "e4m/json/reader.hpp"

namespace e4m::json {

// Follows ".a.b[0].c" from root: keys without '.', '[' or ']', indexes as
// [digits]. The first '.' is optional and "" is the root itself. A missing
// key or index, a type mismatch or a malformed path give a Missing value.
Value find_path(const Value& root, std::string_view path);

// Well-formed and made of printable ASCII only (what find_path accepts).
bool path_valid(std::string_view path);

}  // namespace e4m::json
