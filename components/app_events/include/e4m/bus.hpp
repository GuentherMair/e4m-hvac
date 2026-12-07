#pragma once

#include <cstddef>
#include <cstdint>

#include "e4m/bus_capacity.hpp"
#include "e4m/events.hpp"

// Typed facade over the dedicated app event loop. Pure header: the IDF
// implementation (esp_event) lives in components/app_events/src. Owned
// centrally. Handlers run on the app event task and must return in < 1 ms.
namespace e4m::bus {

enum class Base : uint8_t { Sys, Net, Hvac, Cmd, Sensor, Mqtt, Ui };

template <class E> constexpr Base base_of();
template <> constexpr Base base_of<SysEvent>() { return Base::Sys; }
template <> constexpr Base base_of<NetEvent>() { return Base::Net; }
template <> constexpr Base base_of<HvacEvent>() { return Base::Hvac; }
template <> constexpr Base base_of<CmdEvent>() { return Base::Cmd; }
template <> constexpr Base base_of<SensorEvent>() { return Base::Sensor; }
template <> constexpr Base base_of<MqttEvent>() { return Base::Mqtt; }
template <> constexpr Base base_of<UiEvent>() { return Base::Ui; }

// Creates the loop and its task. Idempotent. Returns false on failure.
bool init();

// Wait for one-shot events a consumer cannot recover from (BootDone,
// ConfigChanged, SensorPresent, MqttLink, SetupMode, TimeSynced, Rebooting).
inline constexpr uint32_t kCriticalWaitMs = 100;

// Copies `size` bytes (<= kMaxEventPayload). timeout_ms = 0: never blocks,
// returns false if the queue is full (the bus counts the drop; it never
// logs on this path). A wait requested on the app loop task itself is
// ignored: it would deadlock the loop.
bool post_raw(Base base, int32_t id, const void* data, size_t size,
              uint32_t timeout_ms = 0);

template <class E, class P>
bool post(E id, const P& payload, uint32_t timeout_ms = 0) {
  static_assert(is_event_payload_v<P>, "payload must be POD and small");
  return post_raw(base_of<E>(), static_cast<int32_t>(id), &payload,
                  sizeof(P), timeout_ms);
}

template <class E>
bool post(E id, uint32_t timeout_ms = 0) {
  return post_raw(base_of<E>(), static_cast<int32_t>(id), nullptr, 0,
                  timeout_ms);
}

// `data` is valid only during the call and may be null for payload-less
// events. Receives every id of the base; filter by `id` yourself.
using Handler = void (*)(void* ctx, int32_t id, const void* data,
                         size_t size);
bool subscribe(Base base, Handler handler, void* ctx);

template <class P>
inline const P& payload_as(const void* data) {
  return *static_cast<const P*>(data);
}

}  // namespace e4m::bus
