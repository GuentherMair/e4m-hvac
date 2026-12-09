#include "e4m/api/api.hpp"

namespace e4m::api {

Api::Api(const ApiDeps& d)
    : open_read_(d.settings), router_(d.clock, d.sessions, d.setup) {
  platform_.clock = &d.clock;
  platform_.sessions = &d.sessions;
  platform_.guard = &d.guard;
  platform_.crypto = &d.crypto;
  platform_.random = &d.random;
  platform_.settings = &d.settings;
  platform_.setup = &d.setup;
  platform_.wifi = &d.wifi;
  platform_.logs = &d.logs;
  platform_.debug = &d.debug;
  platform_.system = &d.system;
  platform_.log = d.log;
  platform_.locks = d.locks;
  platform_.ota = d.ota;
  platform_.build = d.build;
  product_.settings = &d.settings;
  product_.state = &d.state;
  product_.commands = &d.commands;
  router_.set_open_read(&open_read_);
  router_.add_group(platform_routes(platform_));
  router_.add_group(product_routes(product_));
}

}  // namespace e4m::api
