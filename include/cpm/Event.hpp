#ifndef CPM_EVENT_HPP
#define CPM_EVENT_HPP

/// @file cpm/Event.hpp
/// @brief События.
///
/// Всё, что устройство сообщает без запроса, приходит одним кадром класса
/// 0x40: [0x40][x][y][mask][поля в порядке битов mask]. Link разбирает кадр в
/// структуру Event (поле kind говорит, какие остальные поля заполнены) и
/// передаёт в EventSink из poll().
///
/// Заменяет 7 кольцевых очередей, 14 ISR-функций и 7 геттеров оригинала.
/// Четыре младших события относятся к slave-режиму мастера (Node > 0).

#include <array>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Types.hpp"

namespace cpm {

/// Вид события; определяет, какие поля Event заполнены.
enum class EventKind : std::uint8_t {
  BootUp,     ///< node
  Emcy,       ///< node, data[8]
  NmtError,   ///< node, mode
  SdoRead,    ///< index, sub
  SdoWrite,   ///< index, sub, data
  RemotePdo,  ///< cobId
  RxPdo       ///< cobId, data
};

/// @brief Аварийное сообщение (EMCY).
///
/// error code (2 байта), error register, 5 байт manufacturer-specific.
struct EmcyEvent {
  NodeId node{0};
  std::array<std::uint8_t, 8> data{};
};

/// Событие устройства; заполнены только поля, относящиеся к kind.
struct Event {
  EventKind kind = EventKind::BootUp;
  NodeId node{0};
  CobId cobId{0};
  std::uint16_t index = 0;
  std::uint8_t sub = 0;
  std::uint8_t mode = 0;  ///< NmtError: 1 = Guarding, 2 = Heartbeat
  Bytes data;             ///< Emcy / SdoWrite / RxPdo
};

/// @brief Возвращает true, если в маске установлен бит события.
bool hasEvt(EvtMask mask, std::uint8_t bits);

/// @brief Приёмник событий: вызывается из poll(); ctx — произвольный указатель
/// пользователя, переданный вместе с функцией.
using EventSink = void (*)(const Event &event, void *ctx);

}  // namespace cpm

#endif  // CPM_EVENT_HPP
