#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "e4m/mqtt_bridge/ports.hpp"

namespace e4m::fakes {

struct MqttMsg {
  std::string topic;
  std::string payload;
  uint8_t qos = 0;
  bool retain = false;
};

// Records every call in order and can refuse publishes.
class MqttFakeTransport final : public mqtt_bridge::ITransport {
 public:
  struct Op {
    enum class Kind { Publish, Subscribe } kind;
    MqttMsg msg;  // for Subscribe: topic and qos only
  };

  bool publish(std::string_view topic, std::string_view payload, uint8_t qos,
               bool retain) override {
    ++attempts;
    if (should_fail(topic)) {
      ++failed;
      return false;
    }
    MqttMsg m{std::string(topic), std::string(payload), qos, retain};
    published.push_back(m);
    ops.push_back({Op::Kind::Publish, m});
    return true;
  }
  bool subscribe(std::string_view topic, uint8_t qos) override {
    if (fail_subscribe) return false;
    MqttMsg m{std::string(topic), std::string(), qos, false};
    subscribed.push_back(m);
    ops.push_back({Op::Kind::Subscribe, m});
    return true;
  }

  // Test helpers.
  size_t count(std::string_view topic) const {
    size_t n = 0;
    for (const auto& m : published) n += (m.topic == topic);
    return n;
  }
  const MqttMsg* last(std::string_view topic) const {
    for (size_t i = published.size(); i-- > 0;)
      if (published[i].topic == topic) return &published[i];
    return nullptr;
  }
  const MqttMsg* find_prefix(std::string_view prefix, size_t nth = 0) const {
    for (const auto& m : published) {
      if (m.topic.compare(0, prefix.size(), prefix) == 0 && nth-- == 0)
        return &m;
    }
    return nullptr;
  }
  // Index in ops of the first publish to topic, or npos.
  size_t first_op(std::string_view topic) const {
    for (size_t i = 0; i < ops.size(); ++i)
      if (ops[i].msg.topic == topic) return i;
    return npos;
  }
  size_t last_op(std::string_view topic) const {
    size_t idx = npos;
    for (size_t i = 0; i < ops.size(); ++i)
      if (ops[i].msg.topic == topic) idx = i;
    return idx;
  }
  void clear() {
    published.clear();
    subscribed.clear();
    ops.clear();
    attempts = 0;
    failed = 0;
  }

  static constexpr size_t npos = static_cast<size_t>(-1);

  std::vector<MqttMsg> published;
  std::vector<MqttMsg> subscribed;
  std::vector<Op> ops;
  size_t attempts = 0;
  size_t failed = 0;

  // Failure injection.
  bool fail_all = false;
  bool fail_subscribe = false;
  int fail_next = 0;                                 // refuse the next N
  std::function<bool(std::string_view)> fail_topic;  // refuse when true

 private:
  bool should_fail(std::string_view topic) {
    if (fail_all) return true;
    if (fail_next > 0) {
      --fail_next;
      return true;
    }
    return fail_topic && fail_topic(topic);
  }
};

class MqttFakeSink final : public mqtt_bridge::ICommandSink,
                           public mqtt_link::ICoreSink {
 public:
  void submit_hvac(const HvacSetCmd& c) override { hvac.push_back(c); }
  void submit_remote_temp(const RemoteTempCmd& c) override {
    remote.push_back(c);
  }
  void submit_outdoor_temp(const OutdoorTempCmd& c) override {
    outdoor.push_back(c);
  }
  void request_reboot() override { ++reboots; }
  void set_debug(std::optional<bool> mqtt_log,
                 std::optional<bool> packets) override {
    debug.push_back({mqtt_log, packets});
  }

  struct DebugCall {
    std::optional<bool> mqtt_log;
    std::optional<bool> packets;
  };
  std::vector<HvacSetCmd> hvac;
  std::vector<RemoteTempCmd> remote;
  std::vector<OutdoorTempCmd> outdoor;
  std::vector<DebugCall> debug;
  int reboots = 0;
};

class MqttFakeSysInfo final : public mqtt_bridge::ISysInfo {
 public:
  mqtt_bridge::SysInfo read() const override { return info; }
  mqtt_bridge::SysInfo info{182000, "power_on"};
};

}  // namespace e4m::fakes
