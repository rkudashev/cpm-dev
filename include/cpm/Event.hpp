#ifndef CPM_EVENT_HPP
#define CPM_EVENT_HPP

//=========================================================================//
// СОБЫТИЯ (УРОВЕНЬ 3)                                                      //
//=========================================================================//
// Всё, что устройство сообщает без запроса, приходит одним кадром класса
// 0x40: [0x40][x][y][mask][поля в порядке битов mask]. Link разбирает кадр в
// один из вариантов Event и передаёт в EventSink из poll().
//
// Заменяет 7 кольцевых очередей, 14 ISR-функций и 7 геттеров оригинала.
// Четыре младших события относятся к slave-режиму мастера (Node > 0).

#include <array>
#include <cstdint>
#include <functional>
#include <variant>
#include <vector>

#include "cpm/Types.hpp"

namespace cpm {

struct BootUpEvent {
  NodeId node{0};
};

struct EmcyEvent {
  NodeId node{0};
  std::array<uint8_t, 8> data{};  // error code (2), error register, 5 байт manufacturer-specific
};

struct NmtErrorEvent {
  NodeId node{0};
  uint8_t mode = 0;  // 1 = CPM_Node_Guarding_Event, 2 = CPM_Heartbeat_Event
};

// --- slave-режим: чужое устройство обратилось к мастеру как к узлу ---
struct SdoReadEvent {
  uint16_t index = 0;
  uint8_t sub = 0;
};

struct SdoWriteEvent {
  uint16_t index = 0;
  uint8_t sub = 0;
  std::vector<uint8_t> data;
};

struct RemotePdoEvent {
  CobId cobId{0};
};

struct RxPdoEvent {
  CobId cobId{0};
  std::vector<uint8_t> data;
};

using Event = std::variant<BootUpEvent, EmcyEvent, NmtErrorEvent, SdoReadEvent, SdoWriteEvent, RemotePdoEvent, RxPdoEvent>;

// Возвращает true, если в маске установлен бит события.
bool hasEvt(EvtMask mask, uint8_t bits);

using EventSink = std::function<void(const Event &)>;

}  // namespace cpm

#endif  // CPM_EVENT_HPP
