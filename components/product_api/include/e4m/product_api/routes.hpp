#pragma once

#include "e4m/api/router.hpp"
#include "e4m/product_api/ports.hpp"
#include "e4m/settings/settings.hpp"

// hvac, remote_temp, unit and env config.
namespace e4m::api {

struct ProductCtx {
  IStateSource* state = nullptr;  // the limits a command must respect
  ICommandSink* commands = nullptr;
  settings::Settings* settings = nullptr;
};

RouteGroup product_routes(ProductCtx& ctx);

}  // namespace e4m::api
