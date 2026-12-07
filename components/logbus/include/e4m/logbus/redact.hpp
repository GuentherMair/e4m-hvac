#pragma once

#include <cstddef>
#include <string_view>

namespace e4m::logbus {

// Masks secret values in place, keeping length and non-secret text.
void redact(char* line, std::size_t len);

// Writes at most kMaxLineChars bytes of `in` to `out`: truncated to 160
// chars ("..." marker) and redacted. Returns the stored length. Idempotent.
std::size_t prepare_line(std::string_view in, char* out);

}  // namespace e4m::logbus
