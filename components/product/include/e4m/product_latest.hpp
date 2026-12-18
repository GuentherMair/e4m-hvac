#pragma once

#include "e4m/bus_latest_id.hpp"
#include "e4m/product_events.hpp"

// Events of which only the newest value matters.
namespace e4m::product {

inline constexpr bus::LatestId kLatest[] = {
    bus::latest_id<HvacEvent, HvacSettingsEvt>(HvacEvent::Settings),
    bus::latest_id<HvacEvent, HvacStatusEvt>(HvacEvent::Status),
    bus::latest_id<SensorEvent, SensorReading>(SensorEvent::Reading),
};

}  // namespace e4m::product
