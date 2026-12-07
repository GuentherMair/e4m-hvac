#include "e4m/logbus/idf_line.hpp"

namespace e4m::logbus {
namespace {

bool level_from_letter(char c, Level& out) {
  switch (c) {
    case 'E': out = Level::Error; return true;
    case 'W': out = Level::Warn; return true;
    case 'I': out = Level::Info; return true;
    case 'D':
    case 'V': out = Level::Debug; return true;
    default: return false;
  }
}

// Removes "ESC [ ... final" sequences; a truncated one is dropped too.
std::size_t strip_ansi(char* s, std::size_t len) {
  std::size_t out = 0;
  for (std::size_t i = 0; i < len; ++i) {
    if (s[i] == '\033' && i + 1 < len && s[i + 1] == '[') {
      i += 2;
      while (i < len && !(s[i] >= '@' && s[i] <= '~')) ++i;
      continue;
    }
    s[out++] = s[i];
  }
  return out;
}

// Offset just past "X (digits) " or 0 when the line has no such prefix.
std::size_t prefix_length(const char* s, std::size_t len, Level& level) {
  Level found = Level::Info;
  if (len < 4 || s[1] != ' ' || s[2] != '(' ||
      !level_from_letter(s[0], found)) {
    return 0;
  }
  std::size_t i = 3;
  while (i < len && s[i] >= '0' && s[i] <= '9') ++i;
  if (i == 3 || i + 1 >= len || s[i] != ')' || s[i + 1] != ' ') return 0;
  level = found;
  return i + 2;
}

}  // namespace

IdfLine parse_idf_line(char* buf, std::size_t len) {
  len = strip_ansi(buf, len);
  while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) --len;

  IdfLine out;
  const std::size_t skip = prefix_length(buf, len, out.level);
  char* text = buf + skip;
  const std::size_t n = len - skip;
  for (std::size_t i = 0; i < n; ++i) {
    if (static_cast<unsigned char>(text[i]) < 0x20) text[i] = ' ';
  }
  out.text = std::string_view(text, n);
  return out;
}

}  // namespace e4m::logbus
