#pragma once

#include "e4m/api/product_ports.hpp"
#include "e4m/api/router.hpp"
#include "e4m/settings/settings.hpp"

// PRODUCT routes: state, hvac, remote_temp, unit and env config.
namespace e4m::api {

struct ProductCtx {
  settings::Settings* settings = nullptr;
  IStateSource* state = nullptr;
  ICommandSink* commands = nullptr;
};

RouteGroup product_routes(ProductCtx& ctx);

}  // namespace e4m::api
