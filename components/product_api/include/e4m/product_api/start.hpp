#pragma once

#include "e4m/api/product_api.hpp"
#include "e4m/settings/settings.hpp"

namespace e4m::api {

// What api::Deps::product gets: the routes, state and events of the heat pump and
// the sensors.
// One instance; `settings` is used under the lock of each request.
IProductApi& product_api(settings::Settings& settings);

}  // namespace e4m::api
