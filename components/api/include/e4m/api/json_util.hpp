#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "e4m/api/http.hpp"
#include "e4m/json/json.hpp"

// ENGINE: reply builders and strict, typed field readers.
namespace e4m::api {

// {"error":"<code>"[,"field":"<field>"]}; `field` must be a literal name,
// never client text.
void respond_error(Response& r, Err e, std::string_view field = {});
// Status line only (204, 202 without body ...).
void respond_empty(Response& r, uint16_t status);
// {"ok":true}
void respond_ok(Response& r, uint16_t status);
// Commits the writer as the body, or answers 500 when it failed.
void respond_json(Response& r, uint16_t status, const json::Writer& w);

// Parses the body as one JSON object. On failure the reply is written and
// false is returned: bad text -> `json`, a root that is no object -> `invalid`.
bool parse_json_object(const Request& req, json::Document& doc, Response& r);

enum class Get : uint8_t { Ok, Absent, WrongType, TooLong, Range };

// Strings are decoded into buf (cap includes the NUL); TooLong when the
// decoded text does not fit. `null` and other types are WrongType.
Get get_string(const json::Value& obj, std::string_view key, char* buf,
               size_t cap, std::string_view& out);
Get get_bool(const json::Value& obj, std::string_view key, bool& out);
// Whole numbers only (22 and 22.0, not 22.5); Range when outside int32.
Get get_int32(const json::Value& obj, std::string_view key, int32_t& out);
// Finite float; Range when it does not fit a float.
Get get_float(const json::Value& obj, std::string_view key, float& out);

// Maps a failed read to the REST error (Absent -> invalid).
Err err_of(Get g);

// Strict `since=<digits>` style lookup. Absent / Ok / Bad (duplicate key,
// empty or non-digit value, over 10 digits, or beyond uint32).
enum class QueryU32 : uint8_t { Absent, Ok, Bad };
QueryU32 query_u32(std::string_view query, std::string_view key, uint32_t& out);

}  // namespace e4m::api
