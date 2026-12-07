#pragma once

#include <string_view>

#include "e4m/mqtt_bridge/engine_topic.hpp"

// Product part: the topic table of docs/spec/mqtt.md.
namespace e4m::mqtt_bridge {

using Topic = FixedText<kMaxTopic>;

struct Topics {
  FixedText<kMaxBase> base;
  Topic availability;
  Topic hvac_state;
  Topic hvac_set;
  Topic hvac_result;
  Topic hvac_remote_temp;
  Topic env_availability;
  Topic env_state;
  Topic sys_state;
  Topic sys_set;
  Topic debug_log;
  Topic debug_packets;

  // On error every topic is empty.
  TopicError build(std::string_view base_template, std::string_view hostname);
  void clear();
};

}  // namespace e4m::mqtt_bridge
