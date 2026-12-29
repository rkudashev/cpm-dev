#ifndef CPM_NODE_HPP
#define CPM_NODE_HPP

//=========================================================================//
// SLAVE-УЗЕЛ (УРОВЕНЬ 4)                                                   //
//=========================================================================//
// Лёгкий дескриптор: Master + NodeId, собственного состояния нет. Создаётся
// Master::node(). Перед обменом узел должен быть добавлен в мастер
// (Master::addNode или configureFromEds) — иначе устройство не ответит.

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Event.hpp"
#include "cpm/Link.hpp"
#include "cpm/SdoObject.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

// Что мастер знает об узле — из событий устройства (BootUp, EMCY, NMT-error)
// и из своих же завершённых запросов к нему. Обновляется в poll(); сбрасывается
// shutdown() и успешным RemoveNode.
struct NodeStatus {
  bool known = false;  // узел проявлялся: boot-up или успешный ответ на запрос
  bool alive = false;  // на связи: отвечал или посылал boot-up и не было NMT-error
  NmtState nmt = NmtState::Unknown;
  bool emcySeen = false;
  EmcyEvent emcy;               // последнее аварийное сообщение (если emcySeen)
  std::uint32_t bootCount = 0;  // сколько раз поднимался за сеанс
};

class Node {
 public:
  Node(Master &master, NodeId id);

  NodeId id() const {
    return self;
  }

  // --- состояние (ведётся мастером, обновляется в Master::poll()) ---
  NodeStatus status() const;
  bool alive() const;

  // --- NMT ---
  Request nmt(NmtCommand command);  // класс 0x0E
  Request nmtState();               // класс 0x0F; результат — request.get(NmtState &)
  // Heartbeat: период узла (объект 0x1017) и таймаут мастера. По таймауту
  // приходит событие NmtError с mode = 2.
  Request startHeartbeat(milliseconds produceTime, milliseconds consumeTime);  // класс 0x0D
  // Node Guarding: период и число пропусков (timeout = guardTime * lifeTime).
  // По таймауту — NmtError с mode = 1. Не совмещать с Heartbeat.
  Request startGuarding(milliseconds guardTime, std::uint8_t lifeTime);  // класс 0x0C

  // --- SDO ---
  SdoObject sdo(std::uint16_t index, std::uint8_t sub) const;

  // --- Параметры узла в мастере ---
  // Задержка после каждого CAN-сообщения и таймаут ответа узла (класс 0x2A).
  Request setResponseTiming(milliseconds delay, milliseconds responseTimeout);

  // --- SYNC / EMCY: «виртуальные» (список мастера) и «реальные» (объект узла) ---
  Request listSyncId(CobId cobId);  // класс 0x1E
  Request setSyncId(CobId cobId);   // класс 0x17
  Request syncId();                 // класс 0x19; результат — request.get(CobId &)
  Request listEmcyId(CobId cobId);  // класс 0x1F
  Request setEmcyId(CobId cobId);   // класс 0x18
  Request emcyId();                 // класс 0x1A; результат — request.get(CobId &)

  // Последнее EMCY-сообщение узла из устройства (класс 0x1B); результат —
  // request.get(EmcyEvent &). То же событие
  // приходит асинхронно как EventKind::Emcy.
  Request lastEmcy();

  // --- PDO узла ---
  // COB-ID RPDO (класс 0x15) или TPDO (0x16) узла; до kMaxPdoIds.
  Request pdoIds(PdoDirection direction);  // результат — request.get(PdoIdList &)
  // Зарегистрировать PDO с явным mapping (класс 0x1C). До kMaxPdoEntries записей.
  Request installPdo(const PdoMapping &mapping);
  // Удалить mapping-запись (entry = 0 — весь PDO) узла (класс 0x1D).
  Request removePdo(CobId cobId, std::uint8_t entry = 0);
  // Записать одну mapping-запись в PDO узла (класс 0x33).
  Request definePdoEntry(CobId cobId, PdoDirection dir, std::uint8_t entry, std::uint32_t value);

 private:
  Master &master;
  NodeId self;
};

}  // namespace cpm

#endif  // CPM_NODE_HPP
