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
  static constexpr size_t kCap = 72;  // longer than every limit but the URL
  static constexpr size_t kLongCap = 200;  // longer than the URL limit (192)
  char slot[kSlots][kCap];
  char long_slot[kLongCap];
  size_t used = 0;
  bool long_used = false;
  Scratch() = default;
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;
  ~Scratch() {  // PSK, MQTT password, URL
    auth::secure_zero(slot, sizeof slot);
    auth::secure_zero(long_slot, sizeof long_slot);
  }
  char* take() { return used < kSlots ? slot[used++] : nullptr; }
  char* take_long() {
    if (long_used) return nullptr;
    long_used = true;
    return long_slot;
  }
};

struct Fail {
  Err err = Err::Invalid;
  const char* field = "";
};

// Optional field readers for patch parsers. false = `fail` is set.
bool read_opt_string(const json::Value& o, const char* key, Scratch& s,
                     std::optional<std::string_view>& out, Fail& fail);
// Same, for the one text that may exceed Scratch::kCap (env.out_url).
bool read_opt_long_string(const json::Value& o, const char* key, Scratch& s,
                          std::optional<std::string_view>& out, Fail& fail);
bool read_opt_bool(const json::Value& o, const char* key,
                   std::optional<bool>& out, Fail& fail);
bool read_opt_int32(const json::Value& o, const char* key,
                    std::optional<int32_t>& out, Fail& fail);
bool read_opt_float(const json::Value& o, const char* key,
                    std::optional<float>& out, Fail& fail);
bool read_flag(const json::Value& o, const char* key, bool& out, Fail& fail);

// A text token of a closed set, handed on as the enum's number. Anything
// else, a non-string included, is invalid.
template <class ParseFn>
bool read_opt_token(const json::Value& o, const char* key, Scratch& s,
                    ParseFn parse, std::optional<int32_t>& out, Fail& fail) {
  std::optional<std::string_view> text;
  if (!read_opt_string(o, key, s, text, fail)) return false;
  if (!text) return true;
  const auto v = parse(*text);
  if (!v) {
    fail.err = Err::Invalid;
    fail.field = key;
    return false;
  }
  out = static_cast<int32_t>(*v);
  return true;
}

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
