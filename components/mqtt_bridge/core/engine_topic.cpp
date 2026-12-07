#include "e4m/mqtt_bridge/engine_topic.hpp"

namespace e4m::mqtt_bridge {

bool is_topic_char(char c) {
  const auto u = static_cast<unsigned char>(c);
  if (u <= 0x20 || u >= 0x7F) return false;
  return c != '+' && c != '#' && c != '$' && c != '{' && c != '}';
}

bool valid_hostname(std::string_view s) {
  if (s.empty() || s.size() > kMaxHostname) return false;
  if (s.front() == '-' || s.back() == '-') return false;
  for (char c : s) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-';
    if (!ok) return false;
  }
  return true;
}

TopicError check_topic_path(std::string_view s, size_t max) {
  if (s.empty()) return TopicError::Empty;
  if (s.size() > max) return TopicError::TooLong;
  for (char c : s) {
    if (!is_topic_char(c)) return TopicError::BadChar;
  }
  if (s.front() == '/' || s.back() == '/') return TopicError::BadSlash;
  if (s.find("//") != std::string_view::npos) return TopicError::BadSlash;
  return TopicError::None;
}

TopicError expand_base(std::string_view tmpl, std::string_view hostname,
                       FixedText<kMaxBase>& out) {
  out.clear();
  if (tmpl.empty()) return TopicError::Empty;
  if (tmpl.size() > kMaxBaseTemplate) return TopicError::TooLong;
  if (!valid_hostname(hostname)) return TopicError::BadHostname;

  constexpr std::string_view kHost = "{host}";
  FixedText<kMaxBase> tmp;
  for (size_t i = 0; i < tmpl.size();) {
    if (tmpl[i] == '{') {
      if (tmpl.substr(i, kHost.size()) != kHost) {
        return TopicError::BadPlaceholder;
      }
      if (!tmp.append(hostname)) return TopicError::TooLong;
      i += kHost.size();
    } else {
      if (!tmp.append(tmpl.substr(i, 1))) return TopicError::TooLong;
      ++i;
    }
  }
  const TopicError e = check_topic_path(tmp.view(), kMaxBase);
  if (e != TopicError::None) return e;
  out.assign(tmp.view());
  return TopicError::None;
}

bool join_topic(std::string_view base, std::string_view suffix,
                FixedText<kMaxTopic>& out) {
  if (!out.assign(base)) return false;
  if (!suffix.empty() && !out.append("/")) return false;
  return out.append(suffix);
}

}  // namespace e4m::mqtt_bridge
