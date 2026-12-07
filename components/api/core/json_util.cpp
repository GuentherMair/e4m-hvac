#include "e4m/api/json_util.hpp"

#include <cmath>

namespace e4m::api {

void respond_error(Response& r, Err e, std::string_view field) {
  const ErrInfo i = info(e);
  auto w = r.json_writer();
  w.begin_object().key("error").value(i.code);
  if (!field.empty()) w.key("field").value(field);
  w.end_object();
  r.status = i.status;
  r.content_type = ContentType::Json;
  r.body_len = w.size();
  r.error = i.code;
  r.error_field = field;
}

void respond_empty(Response& r, uint16_t status) {
  r.status = status;
  r.content_type = ContentType::None;
  r.body_len = 0;
  r.body_buf[0] = '\0';
}

void respond_ok(Response& r, uint16_t status) {
  auto w = r.json_writer();
  w.begin_object().key("ok").value(true).end_object();
  respond_json(r, status, w);
}

void respond_json(Response& r, uint16_t status, const json::Writer& w) {
  if (!w.complete()) {
    // A document that did not fit must never leave half written.
    respond_error(r, Err::Internal);
    return;
  }
  r.status = status;
  r.content_type = ContentType::Json;
  r.body_len = w.size();
}

bool parse_json_object(const Request& req, json::Document& doc, Response& r) {
  const json::ParseResult pr = doc.parse(req.body);
  if (!pr) {
    respond_error(r, Err::Json);
    return false;
  }
  if (!doc.root().is_object()) {
    respond_error(r, Err::Invalid);
    return false;
  }
  return true;
}

Get get_string(const json::Value& obj, std::string_view key, char* buf,
               size_t cap, std::string_view& out) {
  const json::Value v = obj.get(key);
  if (!v.valid()) return Get::Absent;
  if (!v.is_string() || cap == 0) return Get::WrongType;
  const json::Unescaped u = v.unescape(buf, cap);
  if (!u.ok) return Get::WrongType;
  if (u.truncated) return Get::TooLong;
  out = std::string_view(buf, u.size);
  return Get::Ok;
}

Get get_bool(const json::Value& obj, std::string_view key, bool& out) {
  const json::Value v = obj.get(key);
  if (!v.valid()) return Get::Absent;
  const auto b = v.as_bool();
  if (!b) return Get::WrongType;
  out = *b;
  return Get::Ok;
}

Get get_int32(const json::Value& obj, std::string_view key, int32_t& out) {
  const json::Value v = obj.get(key);
  if (!v.valid()) return Get::Absent;
  if (!v.is_number()) return Get::WrongType;
  if (const auto i = v.as_int64()) {
    if (*i < INT32_MIN || *i > INT32_MAX) return Get::Range;
    out = static_cast<int32_t>(*i);
    return Get::Ok;
  }
  const auto d = v.as_double();
  if (!d) return Get::Range;  // unrepresentable (1e999)
  if (std::floor(*d) != *d) return Get::WrongType;  // 22.5 is not whole
  return Get::Range;  // whole but beyond int64
}

Get get_float(const json::Value& obj, std::string_view key, float& out) {
  const json::Value v = obj.get(key);
  if (!v.valid()) return Get::Absent;
  if (!v.is_number()) return Get::WrongType;
  const auto f = v.as_float();
  if (!f || !std::isfinite(*f)) return Get::Range;
  out = *f;
  return Get::Ok;
}

Err err_of(Get g) {
  switch (g) {
    case Get::TooLong: return Err::Length;
    case Get::Range: return Err::Range;
    case Get::Ok:
    case Get::Absent:
    case Get::WrongType: break;
  }
  return Err::Invalid;
}

QueryU32 query_u32(std::string_view query, std::string_view key,
                   uint32_t& out) {
  QueryU32 result = QueryU32::Absent;
  while (!query.empty()) {
    size_t amp = query.find('&');
    if (amp == std::string_view::npos) amp = query.size();
    const std::string_view pair = query.substr(0, amp);
    query.remove_prefix(amp < query.size() ? amp + 1 : amp);
    const size_t eq = pair.find('=');
    const std::string_view k = pair.substr(0, eq);
    if (k != key) continue;
    if (result != QueryU32::Absent) return QueryU32::Bad;  // duplicate
    if (eq == std::string_view::npos) return QueryU32::Bad;
    const std::string_view val = pair.substr(eq + 1);
    if (val.empty() || val.size() > 10) return QueryU32::Bad;
    uint64_t n = 0;
    for (char c : val) {
      if (c < '0' || c > '9') return QueryU32::Bad;
      n = n * 10 + static_cast<uint64_t>(c - '0');
    }
    if (n > UINT32_MAX) return QueryU32::Bad;
    out = static_cast<uint32_t>(n);
    result = QueryU32::Ok;
  }
  return result;
}

}  // namespace e4m::api
