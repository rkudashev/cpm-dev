#ifndef CPM_FRAME_HPP
#define CPM_FRAME_HPP

//=========================================================================//
// ИСХОДЯЩИЙ КАДР PC -> УСТРОЙСТВО                                          //
//=========================================================================//
// Единственное место, где собираются кадры ':' | LEN | PAYLOAD. Сборка
// входящих — FrameReader.
//   payload — кадр с произвольной полезной нагрузкой (тесты);
//   command — {cls, id[, id_hi], params}: id — 0, 1 или 2 байта по IdKind;
//   cancel  — кадр отмены {0x60, cls, id};
//   tagOnly — кадр из одного тега (keep-alive 0x40, shutdown 0x03).

#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Types.hpp"

namespace cpm {

struct Frame {
  static constexpr std::uint8_t kMark = 0x3A;  // ':'
  static constexpr std::size_t kLengthOffset = 1;
  static constexpr std::size_t kPayloadOffset = 2;

  Frame() = delete;  // только статические функции

  // ':' LEN PAYLOAD. false — нагрузка длиннее kFramePayloadMax (out не меняется).
  static bool payload(Bytes &out, DataView data);
  // Команда: cls, id (по idKind), параметры. false — не влезает в кадр.
  static bool command(Bytes &out, std::uint8_t cls, IdKind idKind, std::uint16_t id, DataView params);
  // Кадр отмены для класса: 4 байта, если класс адресуется по COB-ID (или id
  // передан как COB-ID), иначе 3 байта.
  static void cancel(Bytes &out, std::uint8_t cls, IdKind idKind, std::uint16_t id);
  // ':' 01 TAG.
  static void tagOnly(Bytes &out, std::uint8_t tag);
};

}  // namespace cpm

#endif  // CPM_FRAME_HPP
