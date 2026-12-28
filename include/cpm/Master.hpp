#ifndef CPM_MASTER_HPP
#define CPM_MASTER_HPP

//=========================================================================//
// CANopen-МАСТЕР I-7565-CPM (УРОВЕНЬ 4 — фасад для пользователя)           //
//=========================================================================//
// Все методы, кроме отмеченных, отправляют команду и сразу возвращают
// Request& — смотреть Request::ready()/ok(). Время движется в poll():
// пользователь вызывает его из своего цикла или таймера.
//
//   ComPort port;  SteadyClock clock;  Link link{port, clock};  Master m{link};
//   if (!m.start(NodeId{0}, BaudRate::k125k)) { ... m.error() ... }
//   auto& r = m.addNode(NodeId{5});
//   while (!r.ready()) m.poll();
//
// Исходящие параметры (out) заполняются в момент готовности запроса и должны
// жить до неё.

#include <vector>

#include "cpm/Eds.hpp"
#include "cpm/Link.hpp"
#include "cpm/Node.hpp"
#include "cpm/Pdo.hpp"
#include "cpm/SdoObject.hpp"

namespace cpm {

class Master {
 public:
  explicit Master(Link &link);
  ~Master();  // EdsJob определён в .cpp

  Master(const Master &) = delete;
  Master &operator=(const Master &) = delete;

  // Открыть сеанс: рукопожатие "$00M" -> "!007565CPM" (синхронно, до ~100 мс)
  // и команда InitMaster. nullptr — рукопожатие не прошло, причина в error().
  // self = 0 — обычный мастер; 1..127 — slave-режим.
  Request *start(NodeId self, BaudRate baud);

  // Команда Shutdown (ответа нет), keep-alive выключается, все запросы в
  // полёте завершаются с Error::Cancelled. Порт остаётся открытым.
  void shutdown();

  bool started() const {
    return started_;
  }
  NodeId nodeId() const {
    return nodeId_;
  }
  Error error() const {
    return error_;
  }
  Link &link() {
    return link_;
  }

  // --- дескрипторы ---
  Node node(NodeId id);
  Pdo pdo(CobId id);

  // --- узлы ---
  // AddMode 2 (вручную). delay — пауза после каждого CAN-сообщения,
  // responseTimeout — таймаут ответа узла внутри устройства.
  Request &addNode(NodeId id, milliseconds delay = milliseconds{0}, milliseconds responseTimeout = milliseconds{300});
  Request &removeNode(NodeId id);          // класс 0x0B
  Request &removeAndResetNode(NodeId id);  // класс 0x29

  // Сканировать шину (класс 0x08): узлы, физически присутствующие на шине.
  Request &scan(std::vector<NodeId> &out);
  // Узлы, добавленные в мастер (класс 0x09).
  Request &nodeList(std::vector<NodeId> &out);

  // Настройка узла по EDS: AddNode -> NMT Start -> SYNC/EMCY COB-ID ->
  // RPDO [1400+i] -> TPDO [1800+i] -> InstallPdoList для каждого.
  // Возвращённый запрос завершится, когда выполнится вся цепочка; ошибка
  // любого шага — в нём же. nullptr — EDS не прочитан или Link занят
  // (error() = InvalidArgument / PoolExhausted).
  Request *configureFromEds(NodeId id, const EdsFile &eds, milliseconds delay = milliseconds{0},
                            milliseconds responseTimeout = milliseconds{300});

  // --- мастер ---
  Request &firmwareVersion(uint16_t &out);  // класс 0x05
  Request &setListenOnly(bool enable);      // класс 0x06
  Request &masterMode(uint8_t &out);        // класс 0x07
  Request &canStatus(uint8_t &out);         // класс 0x27

  // --- SYNC ---
  // period = 0 — однократно (times = 0 — бесконечно); до 5 разных SYNC.
  Request &sendSync(CobId cobId, milliseconds period = milliseconds{0}, uint32_t times = 0);

  // --- PDO ---
  // Устройство само опрашивает список PDO по RTR с минимальным периодом
  // (класс 0x23). До 125 COB-ID.
  Request &setPdoRemotePolling(const std::vector<CobId> &cobIds, milliseconds period);
  // Последние данные нескольких PDO одним запросом (класс 0x24). До 25.
  Request &readPdos(const std::vector<CobId> &cobIds, std::vector<PdoData> &out);

  // Приёмник асинхронных событий (BootUp, EMCY, NMT-error, ...). Вызывается
  // из poll().
  void setEventSink(EventSink sink);

  // Один шаг обмена. Возвращает число доставленных событий.
  size_t poll();

 private:
  friend class Node;
  friend class Pdo;
  friend class SdoObject;

  struct EdsJob;

  Request &send(Cmd cmd, IdKind kind, uint16_t id, const Bytes &params = {});
  // Один шаг цепочки EDS. *next = nullptr — шаг без команды. false — цепочка
  // завершена (handle заполнен, edsJob_ сброшен).
  bool nextEdsStep(EdsJob &job, Request **next);
  void finishEds(EdsJob &job, Error error, uint8_t status);
  bool edsPdo(const EdsFile &eds, uint16_t base, PdoDirection dir, PdoMapping &m, bool &end);
  void stepEdsJob();
  Request &installPdoFrame(NodeId node, const PdoMapping &m);

  Link &link_;
  bool started_ = false;
  NodeId nodeId_{0};
  Error error_ = Error::None;
  Request *startRequest_ = nullptr;  // InitMaster в полёте: ждём в poll()
  std::unique_ptr<EdsJob> edsJob_;
};

}  // namespace cpm

#endif  // CPM_MASTER_HPP
