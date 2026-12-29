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
//   if (m.start(NodeId{0}, BaudRate::k125k) == nullptr) { ... m.error() ... }
//   Request r = m.addNode(NodeId{5});
//   while (!r.ready()) m.poll();
//
// Результат читается у готового запроса: request.get(out) (cpm/Decode.hpp) —
// тип out задаёт разбор: NodeList для scan(), uint16_t для firmwareVersion(),
// NmtState для Node::nmtState() и т.д. Выходной параметр нужен только в момент
// чтения.

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Decode.hpp"
#include "cpm/Event.hpp"
#include "cpm/Link.hpp"
#include "cpm/Node.hpp"
#include "cpm/Pdo.hpp"
#include "cpm/SdoObject.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class EdsFile;

class Master {
 public:
  explicit Master(Link &link);
  ~Master() = default;

  Master(const Master &) = delete;
  Master &operator=(const Master &) = delete;
  Master(Master &&) = delete;
  Master &operator=(Master &&) = delete;

  // Открыть сеанс: рукопожатие "$00M" -> "!007565CPM" (синхронно, до ~100 мс)
  // и команда InitMaster. Готовый запрос с ошибкой (InvalidArgument, PortClosed,
  // HandshakeFailed) — сеанс не открыт; причина также в error(). Не освобождайте
  // запрос start() до готовности.
  // self = 0 — обычный мастер; 1..127 — slave-режим.
  Request start(NodeId self, BaudRate baud);

  // Команда Shutdown (ответа нет), keep-alive выключается, все запросы в
  // полёте завершаются с Error::Cancelled. Порт остаётся открытым.
  void shutdown();

  bool started() const {
    return isStarted;
  }
  NodeId nodeId() const {
    return selfId;
  }
  Error error() const {
    return lastError;
  }

  // --- дескрипторы ---
  Node node(NodeId id);
  Pdo pdo(CobId id);

  // --- узлы ---
  // AddMode 2 (вручную). delay — пауза после каждого CAN-сообщения,
  // responseTimeout — таймаут ответа узла внутри устройства.
  Request addNode(NodeId id, milliseconds delay = milliseconds{0}, milliseconds responseTimeout = milliseconds{300});
  Request removeNode(NodeId id);          // класс 0x0B
  Request removeAndResetNode(NodeId id);  // класс 0x29

  // Сканировать шину (класс 0x08): узлы, физически присутствующие на шине.
  // Результат — request.get(NodeList &).
  Request scan();
  // Узлы, добавленные в мастер (класс 0x09). Результат — request.get(NodeList &).
  Request nodeList();

  // Настройка узла по EDS: AddNode -> NMT Start -> SYNC/EMCY COB-ID ->
  // RPDO [1400+i] -> TPDO [1800+i] -> InstallPdoList для каждого.
  // Возвращённый запрос завершится, когда выполнится вся цепочка; ошибка
  // любого шага — в нём же. Готовый запрос с ошибкой — EDS не прочитан, мастер
  // не запущен или цепочка уже идёт (InvalidArgument / NotStarted / Busy;
  // те же коды в error()). eds должен
  // жить до завершения цепочки.
  Request configureFromEds(NodeId id, const EdsFile &eds, milliseconds delay = milliseconds{0},
                           milliseconds responseTimeout = milliseconds{300});

  // --- мастер ---
  Request firmwareVersion();           // класс 0x05; результат — request.get(uint16_t &)
  Request setListenOnly(bool enable);  // класс 0x06
  Request masterMode();                // класс 0x07; результат — request.get(uint8_t &)
  Request canStatus();                 // класс 0x27; результат — request.get(uint8_t &)

  // --- SYNC ---
  // period = 0 — однократно (times = 0 — бесконечно); до 5 разных SYNC.
  Request sendSync(CobId cobId, milliseconds period = milliseconds{0}, std::uint32_t times = 0);

  // --- PDO ---
  // Устройство само опрашивает список PDO по RTR с минимальным периодом
  // (класс 0x23). 1..kMaxPdosPerPolling COB-ID.
  Request setPdoRemotePolling(const FixedArray<CobId, kMaxPdosPerPolling> &cobIds, milliseconds period);
  // Последние данные нескольких PDO одним запросом (класс 0x24). 1..kMaxPdosPerRead.
  // cobIds заполняет вызывающий до вызова; результаты — request.get(io).
  Request readPdos(PdoRead &io);

  // Приёмник асинхронных событий (BootUp, EMCY, NMT-error, ...). Вызывается
  // из poll(); ctx передаётся в приёмник как есть.
  void setEventSink(EventSink sink, void *ctx);

  // Один шаг обмена. Возвращает число доставленных событий.
  std::size_t poll();

  // Через сколько миллисекунд poll() нужно вызвать в следующий раз (keep-alive,
  // таймауты запросов в полёте). Ничего не ждёт — milliseconds::max().
  milliseconds pollDueIn() {
    return channel.nextDueIn();
  }

  // --- отправка команд (ими пользуются Node / Pdo / SdoObject и пользователь) ---
  // Отправить команду от имени мастера; до start() — Error::NotStarted.
  // matchId — id, по которому сопоставляется ответ, если он не совпадает с id
  // в кадре (класс COB-ID-овый, а в кадр идёт node-id).
  Request send(Cmd cmd, IdKind kind, std::uint16_t id, DataView params = DataView{},
               std::uint16_t matchId = Link::kMatchFrameId);
  // Уже завершённый запрос с ошибкой — ответ, когда команду отправить нельзя.
  Request reject(Error error, Cmd cmd);
  // Кадр класса COB-ID без ожидания ответа (Pdo::writeFast, Pdo::remoteFast).
  // false — порт не открыт или запись не удалась.
  bool sendUnconfirmed(Cmd cmd, std::uint16_t cobId, DataView params);
  // Кадр Cmd::InstallPdoList с параметрами mapping.
  Request installPdoFrame(NodeId node, const PdoMapping &m);

 private:
  enum class EdsStepNo : std::uint8_t {
    AddNode,
    NmtStart,
    Sync,
    Emcy,
    Rpdo,
    Tpdo,
    Done
  };

  struct EdsJob {
    Request *handle = nullptr;  // запрос, возвращённый configureFromEds
    Request sub;  // текущая команда цепочки (slot == nullptr — подзапроса нет)
    const EdsFile *eds = nullptr;
    NodeId node{0};
    milliseconds delay{0};
    milliseconds responseTimeout{0};
    EdsStepNo step = EdsStepNo::AddNode;
    std::uint16_t pdoIndex = 0;  // i в [1400+i] / [1800+i]
  };

  struct EdsStep {
    Request request;  // команда шага (hasRequest == false — шаг без команды)
    bool hasRequest = false;
    bool finished = false;  // цепочка завершена (handle заполнен)
  };

  // Один шаг цепочки EDS. Каждый шаг сам переводит job.step.
  void nextEdsStep(EdsJob &job, EdsStep &step);
  void pdoEdsStep(EdsJob &job, PdoDirection dir, EdsStep &step);
  void finishEds(EdsJob &job, Error error, std::uint8_t status);
  // Один PDO из EDS: end = список закончился (секции sub1 нет), has = PDO ставится.
  void edsPdo(const EdsFile &eds, std::uint16_t base, PdoDirection dir, PdoMapping &m, bool &end, bool &has);
  void stepEdsJob();

  Link &channel;
  bool isStarted = false;
  NodeId selfId{0};
  Error lastError = Error::None;
  Request startRequest;  // InitMaster в полёте: ждём в poll() (link == nullptr — ничего не ждём)
  EdsJob edsJob;
  bool edsJobRunning = false;
};

}  // namespace cpm

#endif  // CPM_MASTER_HPP
