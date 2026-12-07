#pragma once

#include <cstddef>
#include <cstdint>

namespace e4m::settings {

// CRC-32/ISO-HDLC (zlib polynomial 0xEDB88320, init/xorout 0xFFFFFFFF).
uint32_t crc32(const uint8_t* data, size_t len);

}  // namespace e4m::settings
