#include "e4m/mqtt_bridge/product_topics.hpp"

namespace e4m::mqtt_bridge {

void Topics::clear() {
  base.clear();
  for (Topic* t : {&availability, &hvac_state, &hvac_set, &hvac_result,
                   &hvac_remote_temp, &env_availability, &env_state,
                   &sys_state, &sys_set, &debug_log, &debug_packets}) {
    t->clear();
  }
}

TopicError Topics::build(std::string_view base_template,
                         std::string_view hostname) {
  clear();
  const TopicError e = expand_base(base_template, hostname, base);
  if (e != TopicError::None) return e;
  struct Entry {
    Topic* topic;
    std::string_view suffix;
  };
  const Entry table[] = {
      {&availability, "availability"},
      {&hvac_state, "hvac/state"},
      {&hvac_set, "hvac/set"},
      {&hvac_result, "hvac/result"},
      {&hvac_remote_temp, "hvac/remote_temp"},
      {&env_availability, "env/availability"},
      {&env_state, "env/state"},
      {&sys_state, "sys/state"},
      {&sys_set, "sys/set"},
      {&debug_log, "debug/log"},
      {&debug_packets, "debug/packets"},
  };
  for (const Entry& en : table) {
    if (!join_topic(base.view(), en.suffix, *en.topic)) {
      clear();
      return TopicError::TooLong;
    }
  }
  return TopicError::None;
}

}  // namespace e4m::mqtt_bridge
