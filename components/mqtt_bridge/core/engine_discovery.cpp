#include "e4m/mqtt_bridge/engine_discovery.hpp"

namespace e4m::mqtt_bridge {

bool config_topic(const DiscoveryContext& ctx, std::string_view component,
                  std::string_view object_id, FixedText<kMaxTopic>& out) {
  return out.assign(ctx.prefix) && out.append("/") &&
         out.append(component) && out.append("/") && out.append(ctx.node) &&
         out.append("/") && out.append(object_id) && out.append("/config");
}

bool unique_id(const DiscoveryContext& ctx, std::string_view object_id,
               FixedText<48>& out) {
  return out.assign(ctx.node) && out.append("_") && out.append(object_id);
}

void write_rel_topic(json::Writer& w, std::string_view key,
                     std::string_view suffix) {
  char buf[64];
  const size_t n = suffix.size() < sizeof buf - 2 ? suffix.size()
                                                   : sizeof buf - 2;
  buf[0] = '~';
  buf[1] = '/';
  for (size_t i = 0; i < n; ++i) buf[2 + i] = suffix[i];
  w.key(key).value(std::string_view(buf, n + 2));
}

void write_entity_header(json::Writer& w, const DiscoveryContext& ctx,
                         std::string_view object_id, std::string_view name) {
  w.key("~").value(ctx.base);
  w.key("name");
  if (name.empty()) {
    w.null();
  } else {
    w.value(name);
  }
  FixedText<48> uid;
  unique_id(ctx, object_id, uid);
  w.key("unique_id").value(uid.view());
  const DeviceInfo& d = ctx.device;
  w.key("device").begin_object();
  w.key("identifiers").begin_array().value(d.identifier).end_array();
  w.key("name").value(d.name);
  w.key("manufacturer").value(d.manufacturer);
  w.key("model").value(d.model);
  w.key("sw_version").value(d.sw_version);
  w.end_object();
}

void write_availability(json::Writer& w,
                        std::initializer_list<AvailabilityEntry> entries) {
  if (entries.size() == 1 && entries.begin()->value_template.empty()) {
    write_rel_topic(w, "availability_topic", entries.begin()->topic);
    return;
  }
  w.key("avty").begin_array();
  for (const AvailabilityEntry& e : entries) {
    w.begin_object();
    write_rel_topic(w, "t", e.topic);
    if (!e.value_template.empty()) w.key("val_tpl").value(e.value_template);
    w.end_object();
  }
  w.end_array();
  w.key("avty_mode").value("all");
}

void DiscoverySequencer::start() {
  active_ = true;
  cursor_ = 0;
}

void DiscoverySequencer::forget() {
  published_ = 0;
  removed_ = 0;
}

DiscoverySequencer::Step DiscoverySequencer::step(
    ITransport& tx, const IEntityCatalog& cat, const DiscoveryContext& ctx,
    char* scratch, size_t cap) {
  if (!active_) return Step::Idle;
  const size_t n = cat.count() < kMaxEntities ? cat.count() : kMaxEntities;
  while (cursor_ < n) {
    const size_t i = cursor_;
    const uint32_t bit = 1u << i;
    FixedText<kMaxTopic> topic;
    if (!config_topic(ctx, cat.component(i), cat.object_id(i), topic)) {
      ++build_failures_;
      ++cursor_;
      continue;
    }
    if (cat.enabled(i)) {
      json::Writer w(scratch, cap);
      if (!cat.build(i, ctx, w) || !w.complete() ||
          w.size() > kMaxDiscoveryPayload) {
        ++build_failures_;
        ++cursor_;
        continue;
      }
      if (!tx.publish(topic.view(), w.view(), kDiscoveryQos, true)) {
        return Step::Failed;
      }
      published_ |= bit;
      removed_ &= ~bit;
    } else {
      if (removed_ & bit) {
        ++cursor_;
        continue;
      }
      if (!tx.publish(topic.view(), std::string_view(), kDiscoveryQos, true)) {
        return Step::Failed;
      }
      removed_ |= bit;
      published_ &= ~bit;
    }
    ++cursor_;
    return Step::Sent;
  }
  active_ = false;
  return Step::Done;
}

}  // namespace e4m::mqtt_bridge
