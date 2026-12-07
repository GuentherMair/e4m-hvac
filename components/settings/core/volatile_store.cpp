#include "e4m/settings/volatile_store.hpp"

#include <cstring>

namespace e4m::settings {

VolatileStore::Slot* VolatileStore::find(const char* key) {
  for (Slot& s : slots_) {
    if (s.used && std::strcmp(s.key, key) == 0) return &s;
  }
  return nullptr;
}

bool VolatileStore::read(const char* key, uint8_t* buf, size_t cap,
                         size_t* len) {
  const Slot* s = find(key);
  if (s == nullptr) {
    if (backing_ != nullptr && keep_key_ != nullptr &&
        std::strcmp(key, keep_key_) == 0) {
      return backing_->read(key, buf, cap, len);
    }
    return false;
  }
  const size_t n = s->len < cap ? s->len : cap;
  if (n != 0) std::memcpy(buf, s->data.data(), n);
  *len = s->len;
  return true;
}

bool VolatileStore::write(const char* key, const uint8_t* data, size_t len) {
  if (len > kMaxBlob || std::strlen(key) > kMaxKey) return false;
  Slot* s = find(key);
  if (s == nullptr) {
    for (Slot& free_slot : slots_) {
      if (!free_slot.used) {
        s = &free_slot;
        break;
      }
    }
    if (s == nullptr) return false;
    std::strcpy(s->key, key);
    s->used = true;
  }
  if (len != 0) std::memcpy(s->data.data(), data, len);
  s->len = static_cast<uint16_t>(len);
  return true;
}

bool VolatileStore::erase_all() {
  for (Slot& s : slots_) s = Slot{};
  return backing_ != nullptr && backing_->erase_all();
}

}  // namespace e4m::settings
