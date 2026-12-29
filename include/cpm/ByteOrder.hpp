#ifndef CPM_BYTEORDER_HPP
#define CPM_BYTEORDER_HPP

//=========================================================================//
// ПОРЯДОК БАЙТОВ                                                           //
//=========================================================================//
// Все 16/32-битные поля кадров — little-endian. Положение поля задаётся
// смещением от начала представления; границы (offset + размер <= size()) —
// обязанность вызывающего кода.

#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"

namespace cpm {

inline void putLe16(Bytes &b, std::uint16_t v) {
  b.push_back(static_cast<std::uint8_t>(v));
  b.push_back(static_cast<std::uint8_t>(v >> 8u));
}

inline void putLe32(Bytes &b, std::uint32_t v) {
  b.push_back(static_cast<std::uint8_t>(v));
  b.push_back(static_cast<std::uint8_t>(v >> 8u));
  b.push_back(static_cast<std::uint8_t>(v >> 16u));
  b.push_back(static_cast<std::uint8_t>(v >> 24u));
}

inline std::uint16_t getLe16(DataView d, std::size_t offset) {
  const std::uint32_t v = static_cast<std::uint32_t>(d[offset]) | (static_cast<std::uint32_t>(d[offset + 1]) << 8u);
  return static_cast<std::uint16_t>(v);
}

inline std::uint32_t getLe32(DataView d, std::size_t offset) {
  std::uint32_t v = static_cast<std::uint32_t>(d[offset]);
  v |= static_cast<std::uint32_t>(d[offset + 1]) << 8u;
  v |= static_cast<std::uint32_t>(d[offset + 2]) << 16u;
  v |= static_cast<std::uint32_t>(d[offset + 3]) << 24u;
  return v;
}

}  // namespace cpm

#endif  // CPM_BYTEORDER_HPP
