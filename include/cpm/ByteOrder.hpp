#ifndef CPM_BYTEORDER_HPP
#define CPM_BYTEORDER_HPP

//=========================================================================//
// ПОРЯДОК БАЙТОВ                                                           //
//=========================================================================//
// Все 16/32-битные поля кадров — little-endian. Единственное исключение —
// индекс в ответе SDO-чтения (big-endian), его разбирает SdoObject.

#include <cstddef>
#include <cstdint>

#include "cpm/Types.hpp"

namespace cpm {

inline void putLe16(Bytes &b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v));
  b.push_back(static_cast<uint8_t>(v >> 8));
}

inline void putLe32(Bytes &b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v));
  b.push_back(static_cast<uint8_t>(v >> 8));
  b.push_back(static_cast<uint8_t>(v >> 16));
  b.push_back(static_cast<uint8_t>(v >> 24));
}

inline uint16_t getLe16(const uint8_t *p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

inline uint32_t getLe32(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace cpm

#endif  // CPM_BYTEORDER_HPP
