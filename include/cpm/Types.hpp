#ifndef CPM_TYPES_HPP
#define CPM_TYPES_HPP

//=========================================================================//
// ТИПЫ-ЗНАЧЕНИЯ УРОВНЯ 3                                                   //
//=========================================================================//
// Сильные типы вместо «uint8_t Node / uint16_t Cobid»: id в кадре — это
// либо узел (1 байт), либо COB-ID (2 байта LE), либо отсутствует. Словарь
// классов команд — здесь же (все значения взяты из оригинальной DLL,
// см. ../I7565CPM_reconstructed/docs/protocol.md §4).

#include <chrono>
#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"

namespace cpm {

using milliseconds = std::chrono::milliseconds;

// --- Классы команд (первый байт полезной нагрузки кадра PC -> устройство) ---
enum class Cmd : std::uint8_t {
  InitMaster = 0x02,
  Shutdown = 0x03,
  GetFirmwareVersion = 0x05,
  SetMasterMode = 0x06,
  GetMasterMode = 0x07,
  ScanNode = 0x08,
  GetNodeList = 0x09,
  AddNode = 0x0A,
  RemoveNode = 0x0B,
  NmtGuarding = 0x0C,
  NmtHeartbeat = 0x0D,
  NmtChangeState = 0x0E,
  NmtGetState = 0x0F,
  SdoRead = 0x10,
  SdoWrite = 0x11,
  SdoAbort = 0x12,
  InstallPdo = 0x13,
  RemovePdo = 0x14,
  GetRxPdoId = 0x15,
  GetTxPdoId = 0x16,
  ChangeSyncId = 0x17,
  ChangeEmcyId = 0x18,
  GetSyncId = 0x19,
  GetEmcyId = 0x1A,
  ReadLastEmcy = 0x1B,
  InstallPdoList = 0x1C,
  RemovePdoList = 0x1D,
  SetSyncList = 0x1E,
  SetEmcyList = 0x1F,
  GetCyclicSync = 0x20,
  SetPdoRemotePolling = 0x23,
  GetMultiPdoData = 0x24,
  GetCanStatus = 0x27,
  RemoveAndResetNode = 0x29,
  DelayAndResponseTimeout = 0x2A,
  PdoWrite = 0x30,
  PdoRemote = 0x31,
  ChangePdoId = 0x32,
  DynamicPdo = 0x33,
  PdoUseEntry = 0x34,
  PdoTxType = 0x35,
  PdoEventTimer = 0x36,
  GetPdoMapInfo = 0x37,
  GetPdoLastData = 0x38,
  SendSyncMsg = 0x39,
  PdoInhibitTime = 0x3A,
  RespondSdo = 0x41,  // slave-режим мастера (Node > 0)
  RespondPdo = 0x42,
  MasterSendBootup = 0x49
};

// Кадр событий устройство -> PC (без запроса).
inline constexpr std::uint8_t kEventClass = 0x40;

// Класс 0x30..0x3A адресуется по COB-ID: в кадре id — 2 байта, в ответе
// заголовок на 1 байт длиннее.
constexpr bool isCobClass(std::uint8_t cls) {
  return cls >= 0x30 && cls <= 0x3A;
}

// Для класса есть кадр отмены (':',3|4,0x60,класс,id). У оригинала его нет
// для 0x2B..0x2F, 0x3A, 0x49 — там отмена не шлётся.
constexpr bool hasCancelFrame(std::uint8_t cls) {
  return (cls >= 0x01 && cls <= 0x2A) || (cls >= 0x30 && cls <= 0x39) || (cls >= 0x40 && cls <= 0x48);
}

// --- Форма тела ответа ------------------------------------------------------
// По ней канал решает, как разбирать ответ, не зная конкретных классов команд.
// Новый класс с особым телом — одна строка в replyForm().
enum class ReplyForm : std::uint8_t {
  Plain,         // тело после заголовка — данные как есть
  Sdo,           // тело SDO: [flag][idx_hi][idx_lo][sub][данные], flag|0x80 — abort
  SegmentedSdo,  // то же, но ответ может прийти сегментами (заголовок с маркером)
  NoDataFlag  // первый байт тела — IsNew, 0xFF — данных нет
};

constexpr ReplyForm replyForm(std::uint8_t cls) {
  ReplyForm form = ReplyForm::Plain;
  if (cls == static_cast<std::uint8_t>(Cmd::SdoRead)) {
    form = ReplyForm::SegmentedSdo;
  } else if (cls == static_cast<std::uint8_t>(Cmd::SdoWrite)) {
    form = ReplyForm::Sdo;
  } else if (cls == static_cast<std::uint8_t>(Cmd::GetPdoLastData) || cls == static_cast<std::uint8_t>(Cmd::ReadLastEmcy)) {
    form = ReplyForm::NoDataFlag;
  }
  return form;
}

// --- Биты маски в кадре событий 0x40 (байт payload[3]) ---
enum class EvtMask : std::uint8_t {
  RxPdo = 0x01,      // к мастеру пришёл RxPDO (slave-режим)
  RemotePdo = 0x02,  // к мастеру пришёл RTR к PDO (slave-режим)
  WriteSdo = 0x04,   // к мастеру пришёл SDO-запрос на запись (slave-режим)
  ReadSdo = 0x08,    // к мастеру пришёл SDO-запрос на чтение (slave-режим)
  NmtError = 0x10,   // таймаут Guarding/Heartbeat
  Emcy = 0x20,       // аварийное сообщение узла
  BootUp = 0x40      // узел поднялся
};

// --- Идентификатор в кадре команды ---
enum class IdKind : std::uint8_t {
  None = 0,  // байта id нет (0x05, 0x07, 0x08, 0x09, 0x20, 0x23, 0x24)
  Node = 1,  // 1 байт — node-id
  Cob = 2    // 2 байта LE — COB-ID
};

// --- Скорость CAN-шины (передаётся устройству в Cmd::InitMaster) ---
enum class BaudRate : std::uint8_t {
  k10k = 0,
  k20k = 1,
  k50k = 2,
  k125k = 3,
  k250k = 4,
  k500k = 5,
  k800k = 6,
  k1000k = 7
};

// --- NMT: команда (запись) и состояние (чтение) — коды разные ---
enum class NmtCommand : std::uint8_t {
  Start = 1,
  Stop = 2,
  PreOperational = 128,
  ResetNode = 129,
  ResetCommunication = 130
};

enum class NmtState : std::uint8_t {
  Stopped = 4,
  Operational = 5,
  PreOperational = 127,
  Unknown = 0
};

// --- Сильные идентификаторы -------------------------------------------------
struct NodeId {
  std::uint8_t value = 0;

  constexpr bool valid() const {
    return value <= 127;
  }
};

struct CobId {
  std::uint16_t value = 0;

  constexpr bool valid() const {
    return value <= 0x7FF;
  }
};

// Запись объектного словаря CANopen.
struct ObjectIndex {
  std::uint16_t index = 0;
  std::uint8_t sub = 0;

  constexpr bool operator==(const ObjectIndex &o) const {
    return index == o.index && sub == o.sub;
  }
  constexpr bool operator!=(const ObjectIndex &o) const {
    return !(*this == o);
  }
};

// Направление PDO: 0 — RPDO (принимает узел), 1 — TPDO (передаёт узел).
enum class PdoDirection : std::uint8_t {
  Rx = 0,
  Tx = 1
};

// Описание PDO — параметры кадра Cmd::InstallPdoList и разбора ответа
// Cmd::GetPdoMapInfo.
struct PdoMapping {
  CobId cobId;
  PdoDirection direction = PdoDirection::Rx;
  std::uint16_t number = 0;                           // PDO_No, 0..511
  std::uint8_t txType = 0xFF;                         // тип передачи
  std::uint16_t eventTimer = 0;                       // мс, для TPDO
  FixedArray<std::uint32_t, kMaxPdoEntries> entries;  // mapping: index<<16 | sub<<8 | len

  // Максимальное число записей, которое влезает в кадр (LEN <= 255).
  static constexpr std::size_t kMaxEntries = kMaxPdoEntries;
};

}  // namespace cpm

#endif  // CPM_TYPES_HPP
