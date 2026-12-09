#include "e4m/api/config_engine.hpp"

namespace e4m::api {
namespace {

bool fail_with(Get g, const char* key, Fail& fail) {
  fail.err = err_of(g);
  fail.field = key;
  return false;
}

}  // namespace

bool read_opt_string(const json::Value& o, const char* key, Scratch& s,
                     std::optional<std::string_view>& out, Fail& fail) {
  char* buf = s.take();
  if (buf == nullptr) return fail_with(Get::WrongType, key, fail);
  std::string_view v;
  const Get g = get_string(o, key, buf, Scratch::kCap, v);
  if (g == Get::Absent) return true;
  if (g != Get::Ok) return fail_with(g, key, fail);
  out = v;
  return true;
}

bool read_opt_long_string(const json::Value& o, const char* key, Scratch& s,
                          std::optional<std::string_view>& out, Fail& fail) {
  char* buf = s.take_long();
  if (buf == nullptr) return fail_with(Get::WrongType, key, fail);
  std::string_view v;
  const Get g = get_string(o, key, buf, Scratch::kLongCap, v);
  if (g == Get::Absent) return true;
  if (g != Get::Ok) return fail_with(g, key, fail);
  out = v;
  return true;
}

bool read_opt_bool(const json::Value& o, const char* key,
                   std::optional<bool>& out, Fail& fail) {
  bool v = false;
  const Get g = get_bool(o, key, v);
  if (g == Get::Absent) return true;
  if (g != Get::Ok) return fail_with(g, key, fail);
  out = v;
  return true;
}

bool read_opt_int32(const json::Value& o, const char* key,
                    std::optional<int32_t>& out, Fail& fail) {
  int32_t v = 0;
  const Get g = get_int32(o, key, v);
  if (g == Get::Absent) return true;
  if (g != Get::Ok) return fail_with(g, key, fail);
  out = v;
  return true;
}

bool read_opt_float(const json::Value& o, const char* key,
                    std::optional<float>& out, Fail& fail) {
  float v = 0;
  const Get g = get_float(o, key, v);
  if (g == Get::Absent) return true;
  if (g != Get::Ok) return fail_with(g, key, fail);
  out = v;
  return true;
}

bool read_flag(const json::Value& o, const char* key, bool& out, Fail& fail) {
  const Get g = get_bool(o, key, out);
  if (g == Get::Absent) return true;
  if (g != Get::Ok) return fail_with(g, key, fail);
  return true;
}

bool settings_ok(const settings::Result& r, Response& resp) {
  switch (r.status) {
    case settings::Status::Ok: return true;
    case settings::Status::Invalid:
      if (!r.errors.empty()) {
        respond_error(resp, from_settings(r.errors[0].code), r.errors[0].field);
      } else {
        respond_error(resp, Err::Invalid);
      }
      return false;
    case settings::Status::ReadOnly:
      respond_error(resp, Err::Busy);
      return false;
    case settings::Status::StoreFailed:
      respond_error(resp, Err::Internal);
      return false;
  }
  respond_error(resp, Err::Internal);
  return false;
}

}  // namespace e4m::api
