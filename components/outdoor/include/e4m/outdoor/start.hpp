#pragma once

#include <cstddef>
#include <cstdint>

namespace e4m::outdoor {

constexpr size_t kMaxUrl = 192;  // settings: env.out_url
constexpr size_t kMaxPath = 32;  // settings: env.out_path

// What the poller needs from the env and unit settings. It holds the URL,
// which may carry an API key: never log it.
struct RestConfig {
  bool active = false;  // the REST source is selected and has a URL
  char url[kMaxUrl + 1] = {};
  char path[kMaxPath + 1] = {};
  uint32_t interval_s = 600;
  bool fahrenheit = false;
};

// Runs on the outdoor task, not on the app event task. false = keep the
// values in force.
using RestConfigFn = bool (*)(void* ctx, RestConfig* out);

struct Deps {
  RestConfigFn config = nullptr;  // null: the source stays off
  void* ctx = nullptr;
};

// Owner task "outdoor": GETs the URL every interval while the Wi-Fi station
// has an address (https also needs a valid clock) and posts
// CMD_OUTDOOR_TEMP. The task exists only while the REST source is selected:
// start() creates it if so, CONFIG_CHANGED(Env, Unit) creates it later, and
// it ends itself when the source is switched off. Idempotent.
bool start(const Deps& deps);

}  // namespace e4m::outdoor
