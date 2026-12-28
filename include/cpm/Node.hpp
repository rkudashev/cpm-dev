#ifndef CPM_NODE_HPP
#define CPM_NODE_HPP

//=========================================================================//
// SLAVE-УЗЕЛ (УРОВЕНЬ 4)                                                   //
//=========================================================================//
// Лёгкий дескриптор: Master + NodeId, собственного состояния нет. Создаётся
// Master::node(). Перед обменом узел должен быть добавлен в мастер
// (Master::addNode или configureFromEds) — иначе устройство не ответит.

#include "cpm/Event.hpp"
#include "cpm/Request.hpp"
#include "cpm/SdoObject.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

class Node {
 public:
  Node(Master &master, NodeId id);

  NodeId id() const {
    return id_;
  }

  // --- NMT ---
  Request &nmt(NmtCommand command);  // класс 0x0E
  Request &nmtState(NmtState &out);  // класс 0x0F
  // Heartbeat: период узла (объект 0x1017) и таймаут мастера. По таймауту
  // приходит событие NmtErrorEvent с mode = 2.
  Request &startHeartbeat(milliseconds produceTime, milliseconds consumeTime);  // класс 0x0D
  // Node Guarding: период и число пропусков (timeout = guardTime * lifeTime).
  // По таймауту — NmtErrorEvent с mode = 1. Не совмещать с Heartbeat.
  Request &startGuarding(milliseconds guardTime, uint8_t lifeTime);  // класс 0x0C

  // --- SDO ---
  SdoObject sdo(uint16_t index, uint8_t sub) const;

  // --- Параметры узла в мастере ---
  // Задержка после каждого CAN-сообщения и таймаут ответа узла (класс 0x2A).
  Request &setResponseTiming(milliseconds delay, milliseconds responseTimeout);

  // --- SYNC / EMCY: «виртуальные» (список мастера) и «реальные» (объект узла) ---
  Request &listSyncId(CobId cobId);  // класс 0x1E
  Request &setSyncId(CobId cobId);   // класс 0x17
  Request &syncId(CobId &out);       // класс 0x19
  Request &listEmcyId(CobId cobId);  // класс 0x1F
  Request &setEmcyId(CobId cobId);   // класс 0x18
  Request &emcyId(CobId &out);       // класс 0x1A

  // Последнее EMCY-сообщение узла из устройства (класс 0x1B). То же событие
  // приходит асинхронно как EmcyEvent.
  Request &lastEmcy(EmcyEvent &out);

  // --- PDO узла ---
  Request &pdoIds(PdoDirection direction, std::vector<CobId> &out);  // класс 0x15 / 0x16
  // Зарегистрировать PDO с явным mapping (класс 0x1C). До 61 записи.
  Request &installPdo(const PdoMapping &mapping);
  // Удалить mapping-запись (entry = 0 — весь PDO) узла (класс 0x1D).
  Request &removePdo(CobId cobId, uint8_t entry = 0);
  // Записать одну mapping-запись в PDO узла (класс 0x33).
  Request &definePdoEntry(CobId cobId, PdoDirection dir, uint8_t entry, uint32_t value);

 private:
  Master &master_;
  NodeId id_;
};

}  // namespace cpm

#endif  // CPM_NODE_HPP
