#include "e4m/settings/result.hpp"

#include <cstring>

namespace e4m::settings {

bool Errors::has(const char* field, ErrorCode code) const {
  for (const FieldError& e : *this) {
    if (e.code == code && std::strcmp(e.field, field) == 0) return true;
  }
  return false;
}

const char* to_string(ErrorCode c) {
  switch (c) {
    case ErrorCode::Range: return "range";
    case ErrorCode::Format: return "format";
    case ErrorCode::Length: return "length";
    case ErrorCode::Required: return "required";
    case ErrorCode::Cross: return "cross";
  }
  return "?";
}

const char* to_string(Status s) {
  switch (s) {
    case Status::Ok: return "ok";
    case Status::Invalid: return "invalid";
    case Status::ReadOnly: return "read_only";
    case Status::StoreFailed: return "store_failed";
  }
  return "?";
}

const char* to_string(LoadStatus s) {
  switch (s) {
    case LoadStatus::Ok: return "ok";
    case LoadStatus::Missing: return "missing";
    case LoadStatus::Oversized: return "oversized";
    case LoadStatus::Truncated: return "truncated";
    case LoadStatus::BadCrc: return "bad_crc";
    case LoadStatus::BadVersion: return "bad_version";
    case LoadStatus::NewerVersion: return "newer_version";
    case LoadStatus::BadPayload: return "bad_payload";
  }
  return "?";
}

}  // namespace e4m::settings
