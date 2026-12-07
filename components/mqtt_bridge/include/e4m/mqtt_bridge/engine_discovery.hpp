#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>

#include "e4m/json/json.hpp"
#include "e4m/mqtt_bridge/engine_topic.hpp"
#include "e4m/mqtt_bridge/ports.hpp"

// Generic engine part: Home Assistant discovery framework. The entity list
// and every payload detail belong to a product catalog.
namespace e4m::mqtt_bridge {

constexpr size_t kMaxDiscoveryPayload = 3072;
constexpr size_t kMaxEntities = 32;
constexpr uint8_t kDiscoveryQos = 1;

struct DeviceInfo {
  std::string_view identifier;
  std::string_view name;
  std::string_view manufacturer;
  std::string_view model;
  std::string_view sw_version;
};

struct DiscoveryContext {
  std::string_view prefix;  // e.g. "homeassistant"
  std::string_view node;    // 6 hex digits
  std::string_view base;    // expanded base topic, sent once as "~"
  DeviceInfo device;
};

class IEntityCatalog {
 public:
  virtual ~IEntityCatalog() = default;
  virtual size_t count() const = 0;  // <= kMaxEntities
  // true: announce; false: make sure no retained config remains.
  virtual bool enabled(size_t i) const = 0;
  virtual std::string_view component(size_t i) const = 0;
  virtual std::string_view object_id(size_t i) const = 0;
  // Writes one complete JSON object; false when it did not fit.
  virtual bool build(size_t i, const DiscoveryContext& ctx,
                     json::Writer& w) const = 0;
};

// <prefix>/<component>/<node>/<object_id>/config
bool config_topic(const DiscoveryContext& ctx, std::string_view component,
                  std::string_view object_id, FixedText<kMaxTopic>& out);
// <node>_<object_id>
bool unique_id(const DiscoveryContext& ctx, std::string_view object_id,
               FixedText<48>& out);

// Writes "~", "name" (null when empty), "unique_id" and "device".
void write_entity_header(json::Writer& w, const DiscoveryContext& ctx,
                         std::string_view object_id, std::string_view name);
struct AvailabilityEntry {
  constexpr AvailabilityEntry(std::string_view t,
                              std::string_view tpl = std::string_view())
      : topic(t), value_template(tpl) {}
  std::string_view topic;           // relative to the base
  std::string_view value_template;  // empty: the payload is online/offline
};
// One plain topic ("availability" -> "~/availability"): availability_topic.
// Otherwise a list (HA abbreviations avty/t/val_tpl) that must ALL be online;
// a template maps a state topic's payload to online/offline.
void write_availability(json::Writer& w,
                        std::initializer_list<AvailabilityEntry> entries);
// "~/<suffix>" as a JSON string value, bounded.
void write_rel_topic(json::Writer& w, std::string_view key,
                     std::string_view suffix);

// Walks the catalog one message per step() so nothing blocks. A pass sends a
// config for every enabled entity and one empty retained payload for every
// disabled entity that was not already removed since boot.
class DiscoverySequencer {
 public:
  enum class Step : uint8_t { Idle, Sent, Failed, Done };

  void start();  // begin a full pass
  void cancel() { active_ = false; }
  bool active() const { return active_; }
  // Forget what the broker holds (broker or topic prefix changed).
  void forget();
  Step step(ITransport& tx, const IEntityCatalog& cat,
            const DiscoveryContext& ctx, char* scratch, size_t cap);
  uint32_t build_failures() const { return build_failures_; }
  uint32_t published_mask() const { return published_; }

 private:
  bool active_ = false;
  size_t cursor_ = 0;
  uint32_t published_ = 0;
  uint32_t removed_ = 0;
  uint32_t build_failures_ = 0;
};

}  // namespace e4m::mqtt_bridge
