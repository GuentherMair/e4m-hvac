#pragma once

#include <string_view>

#include "e4m/mqtt_link/core_topics.hpp"

// Product part: the topic table of docs/spec/mqtt.md.
namespace e4m::mqtt_bridge {

using namespace mqtt_link;

struct Topics : CoreTopics {
  Topic hvac_state;
  Topic hvac_set;
  Topic hvac_result;
  Topic hvac_remote_temp;
  Topic env_availability;
  Topic env_state;

  // On error every topic is empty.
  TopicError build(std::string_view base_template, std::string_view hostname) {
    return build_all(base_template, hostname,
                     {{&hvac_state, "hvac/state"},
                      {&hvac_set, "hvac/set"},
                      {&hvac_result, "hvac/result"},
                      {&hvac_remote_temp, "hvac/remote_temp"},
                      {&env_availability, "env/availability"},
                      {&env_state, "env/state"}});
  }
};

}  // namespace e4m::mqtt_bridge
