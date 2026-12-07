#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/api/json_util.hpp"
#include "e4m/auth/ct.hpp"
#include "e4m/settings/settings.hpp"

// ENGINE: generic GET/PUT /api/config/<group>. A group is a traits struct
// with `using Codec`, `static bool parse(value, Scratch&, Patch&, Fail&)`
// and `static void write(Writer&, const Public&)`.
namespace e4m::api {

// Decoded string storage that outlives the patch built from it.
struct Scratch {
  static constexpr size_t kSlots = 5;
  static constexpr size_t kCap = 72;  // longer than every settings limit
  char slot[kSlots][kCap];
  size_t used = 0;
  Scratch() = default;
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;
  ~Scratch() { auth::secure_zero(slot, sizeof slot); }  // PSK, MQTT password
  char* take() { return used < kSlots ? slot[used++] : nullptr; }
};

struct Fail {
  Err err = Err::Invalid;
  const char* field = "";
};

// Optional field readers for patch parsers. false = `fail` is set.
bool read_opt_string(const json::Value& o, const char* key, Scratch& s,
                     std::optional<std::string_view>& out, Fail& fail);
bool read_opt_bool(const json::Value& o, const char* key,
                   std::optional<bool>& out, Fail& fail);
bool read_opt_int32(const json::Value& o, const char* key,
                    std::optional<int32_t>& out, Fail& fail);
bool read_opt_float(const json::Value& o, const char* key,
                    std::optional<float>& out, Fail& fail);
bool read_flag(const json::Value& o, const char* key, bool& out, Fail& fail);

// Maps a settings result onto the reply. True when the update succeeded.
bool settings_ok(const settings::Result& r, Response& resp);

template <class T>
void config_get(settings::Settings& s, Response& resp) {
  auto w = resp.json_writer();
  T::write(w, s.template view<typename T::Codec>());
  respond_json(resp, 200, w);
}

template <class T>
void config_put(settings::Settings& s, const Request& req, Response& resp) {
  json::Document doc;
  if (!parse_json_object(req, doc, resp)) return;
  Scratch scratch;
  typename T::Codec::Patch patch;
  Fail fail;
  if (!T::parse(doc.root(), scratch, patch, fail)) {
    respond_error(resp, fail.err, fail.field);
    return;
  }
  if (!settings_ok(s.update(patch), resp)) return;
  auto w = resp.json_writer();
  T::write(w, s.template view<typename T::Codec>());
  respond_json(resp, 200, w);
}

}  // namespace e4m::api
