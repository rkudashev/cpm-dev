#ifndef CPM_NODE_HPP
#define CPM_NODE_HPP

/// @file cpm/Node.hpp
/// @brief Узел CANopen.
///
/// Лёгкий дескриптор: Master + NodeId, собственного состояния нет. Создаётся
/// Master::node(). Перед обменом узел должен быть добавлен в мастер
/// (Master::addNode или configureFromEds) — иначе устройство не ответит.

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Event.hpp"
#include "cpm/Link.hpp"
#include "cpm/SdoObject.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

/// Что мастер знает об узле — из событий устройства (BootUp, EMCY, NMT-error)
/// и из своих же завершённых запросов к нему. Обновляется в Master::poll();
/// сбрасывается shutdown() и успешным RemoveNode.
struct NodeStatus {
  bool known = false;  ///< Узел проявлялся: boot-up или успешный ответ на запрос.
  bool alive = false;  ///< На связи: отвечал или посылал boot-up и не было NMT-error.
  NmtState nmt = NmtState::Unknown;  ///< Последнее известное NMT-состояние.
  bool emcySeen = false;             ///< Приходило аварийное сообщение.
  EmcyEvent emcy;                    ///< Последнее аварийное сообщение (если emcySeen).
  std::uint32_t bootCount = 0;       ///< Сколько раз поднимался за сеанс.
};

/// Узел CANopen (дескриптор: Master + node-id).
class Node {
 public:
  Node(Master &master, NodeId id);

  /// Node-id узла.
  NodeId id() const {
    return self;
  }

  /// @brief Статус узла по данным мастера (ведётся в Master::poll()).
  NodeStatus status() const;

  /// @brief На связи ли узел (NodeStatus::alive).
  bool alive() const;

  /// @brief Послать NMT-команду (класс 0x0E).
  Request nmt(NmtCommand command);

  /// @brief Прочитать NMT-состояние узла (класс 0x0F).
  ///
  /// Результат — request.get(NmtState &); успешный ответ запоминается в status().
  Request nmtState();

  /// @brief Запустить Heartbeat (класс 0x0D).
  ///
  /// По таймауту приходит событие EventKind::NmtError с mode = 2.
  /// @param produceTime  Период Heartbeat узла (объект 0x1017), мс.
  /// @param consumeTime  Таймаут мастера, мс.
  Request startHeartbeat(milliseconds produceTime, milliseconds consumeTime);

  /// @brief Запустить Node Guarding (класс 0x0C).
  ///
  /// Таймаут = guardTime * lifeTime; по его истечении — NmtError с mode = 1.
  /// Не совмещать с Heartbeat.
  /// @param guardTime Период опроса, мс.
  /// @param lifeTime  Число пропусков до таймаута.
  Request startGuarding(milliseconds guardTime, std::uint8_t lifeTime);

  /// @brief Дескриптор записи объектного словаря узла.
  SdoObject sdo(std::uint16_t index, std::uint8_t sub) const;

  /// @brief Задержка после каждого CAN-сообщения и таймаут ответа узла
  /// внутри устройства (класс 0x2A).
  Request setResponseTiming(milliseconds delay, milliseconds responseTimeout);

  /// @brief Добавить COB-ID в список SYNC мастера (класс 0x1E).
  Request listSyncId(CobId cobId);

  /// @brief Записать COB-ID SYNC в объекте 0x1005 узла (класс 0x17).
  Request setSyncId(CobId cobId);

  /// @brief Прочитать COB-ID SYNC узла (класс 0x19).
  ///
  /// Результат — request.get(CobId &).
  Request syncId();

  /// @brief Добавить COB-ID в список EMCY мастера (класс 0x1F).
  Request listEmcyId(CobId cobId);

  /// @brief Записать COB-ID EMCY в объекте 0x1014 узла (класс 0x18).
  Request setEmcyId(CobId cobId);

  /// @brief Прочитать COB-ID EMCY узла (класс 0x1A).
  ///
  /// Результат — request.get(CobId &).
  Request emcyId();

  /// @brief Последнее EMCY-сообщение узла из устройства (класс 0x1B).
  ///
  /// Результат — request.get(EmcyEvent &); успешный ответ запоминается в
  /// status(). То же событие приходит асинхронно как EventKind::Emcy.
  Request lastEmcy();

  /// @brief COB-ID RPDO (0x15) или TPDO (0x16) узла.
  ///
  /// Результат — request.get(PdoIdList &), до kMaxPdoIds записей.
  Request pdoIds(PdoDirection direction);

  /// @brief Зарегистрировать PDO с явным mapping (класс 0x1C).
  ///
  /// Больше kMaxPdoEntries записей — готовый запрос с Error::LimitExceeded.
  Request installPdo(const PdoMapping &mapping);

  /// @brief Удалить mapping-запись узла (класс 0x1D).
  /// @param cobId COB-ID PDO.
  /// @param entry Номер записи; 0 — весь PDO.
  Request removePdo(CobId cobId, std::uint8_t entry = 0);

  /// @brief Записать одну mapping-запись в PDO узла (класс 0x33).
  /// @param cobId COB-ID PDO.
  /// @param dir   Направление PDO.
  /// @param entry Номер записи.
  /// @param value index << 16 | sub << 8 | len.
  Request definePdoEntry(CobId cobId, PdoDirection dir, std::uint8_t entry, std::uint32_t value);

 private:
  Master &master;
  NodeId self;
};

}  // namespace cpm

#endif  // CPM_NODE_HPP
