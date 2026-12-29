#ifndef CPM_MASTER_HPP
#define CPM_MASTER_HPP

/// @file cpm/Master.hpp
/// @brief CANopen-мастер I-7565-CPM.
///
/// Фасад для пользователя. Все методы, кроме отмеченных, отправляют команду и
/// сразу возвращают Request по значению — смотреть ready()/ok(). Время
/// движется в poll(): пользователь вызывает его из своего цикла или таймера.
///
/// Результат читается у готового запроса: request.get(out) (cpm/Decode.hpp) —
/// тип out задаёт разбор: NodeList для scan(), uint16_t для firmwareVersion(),
/// NmtState для Node::nmtState() и т.д. Выходной параметр нужен только в
/// момент чтения.
///
/// Мастер наблюдает за каналом (события и завершённые запросы) и ведёт
/// статус каждого узла — nodeStatus(), Node::status().
///
/// @code{.cpp}
/// cpm::ComPort port;
/// cpm::SteadyClock clock;
/// cpm::Link link{port, clock};
/// cpm::Master master{link};
/// port.open("COM5", 921600);
///
/// cpm::Request start = master.start(cpm::NodeId{0}, cpm::BaudRate::k125k);
/// while (!start.ready()) master.poll();
/// start.release();
///
/// cpm::Request added = master.addNode(cpm::NodeId{7});
/// while (!added.ready()) master.poll();
/// added.release();
/// @endcode

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Decode.hpp"
#include "cpm/EdsSequence.hpp"
#include "cpm/Event.hpp"
#include "cpm/Link.hpp"
#include "cpm/Node.hpp"
#include "cpm/Pdo.hpp"
#include "cpm/SdoObject.hpp"
#include "cpm/Types.hpp"

#include <array>

namespace cpm {

/// CANopen-мастер I-7565-CPM.
class Master {
 public:
  /// Мастер над каналом link.
  explicit Master(Link &link);

  ~Master() = default;

  Master(const Master &) = delete;
  Master &operator=(const Master &) = delete;
  Master(Master &&) = delete;
  Master &operator=(Master &&) = delete;

  /// @brief Открыть сеанс: рукопожатие "$00M" -> "!007565CPM" (синхронно,
  /// до ~100 мс) и команда InitMaster.
  ///
  /// Запрос start() не освобождайте до готовности: started() станет true
  /// после успешного ответа в poll().
  /// @param self 0 — обычный мастер; 1..127 — slave-режим.
  /// @param baud Скорость CAN-шины.
  /// @return Pending-запрос на InitMaster либо готовый запрос с ошибкой
  ///         (InvalidArgument, PortClosed, HandshakeFailed) — сеанс не открыт;
  ///         причина также в error().
  Request start(NodeId self, BaudRate baud);

  /// @brief Закрыть сеанс: команда Shutdown (ответа нет), keep-alive
  /// выключается, все запросы в полёте завершаются с Error::Cancelled,
  /// статусы узлов сбрасываются. Порт остаётся открытым.
  void shutdown();

  /// Сеанс открыт (InitMaster подтверждён).
  bool started() const {
    return isStarted;
  }

  /// Node-id мастера (0, если сеанс не открыт).
  NodeId nodeId() const {
    return selfId;
  }

  /// Причина последнего отказа start()/configureFromEds().
  Error error() const {
    return lastError;
  }

  /// @brief Дескриптор узла.
  Node node(NodeId id);

  /// @brief Дескриптор PDO.
  Pdo pdo(CobId id);

  /// @brief Добавить узел в мастер, AddMode 2 (вручную) — класс 0x0A.
  ///
  /// Перед обменом узел должен быть добавлен (здесь или configureFromEds).
  /// @param id               Узел.
  /// @param delay            Пауза после каждого CAN-сообщения, мс.
  /// @param responseTimeout  Таймаут ответа узла внутри устройства, мс.
  Request addNode(NodeId id, milliseconds delay = milliseconds{0}, milliseconds responseTimeout = milliseconds{300});

  /// @brief Удалить узел из мастера (класс 0x0B).
  ///
  /// Успешный ответ сбрасывает nodeStatus(id).
  Request removeNode(NodeId id);

  /// @brief Удалить узел и перезапустить его по NMT (класс 0x29).
  Request removeAndResetNode(NodeId id);

  /// @brief Сканировать шину: узлы, физически присутствующие (класс 0x08,
  /// весь диапазон 1..127).
  ///
  /// Результат — request.get(NodeList &).
  Request scan();

  /// @brief Узлы, добавленные в мастер (класс 0x09).
  ///
  /// Результат — request.get(NodeList &).
  Request nodeList();

  /// @brief Настроить узел по EDS цепочкой команд (EdsSequence): AddNode ->
  /// NMT Start -> SYNC/EMCY COB-ID -> RPDO [1400+i] -> TPDO [1800+i] ->
  /// InstallPdoList для каждого.
  ///
  /// Возвращённый запрос завершится, когда выполнится вся цепочка; ошибка
  /// любого шага — в нём же.
  /// @param id  Узел.
  /// @param eds Файл; должен жить до завершения цепочки.
  /// @param delay            Пауза после каждого CAN-сообщения, мс.
  /// @param responseTimeout  Таймаут ответа узла внутри устройства, мс.
  /// @return Pending-запрос цепочки либо готовый запрос с ошибкой: EDS не
  ///         прочитан, мастер не запущен или цепочка уже идёт (InvalidArgument,
  ///         NotStarted, Busy, PoolExhausted; те же коды в error()).
  Request configureFromEds(NodeId id, const EdsFile &eds, milliseconds delay = milliseconds{0},
                           milliseconds responseTimeout = milliseconds{300});

  /// @brief Версия прошивки устройства (класс 0x05).
  ///
  /// Результат — request.get(uint16_t &).
  Request firmwareVersion();

  /// @brief Режим мастера «только слушать» (класс 0x06).
  Request setListenOnly(bool enable);

  /// @brief Режим мастера (класс 0x07).
  ///
  /// Результат — request.get(uint8_t &).
  Request masterMode();

  /// @brief Состояние CAN-контроллера (класс 0x27).
  ///
  /// Результат — request.get(uint8_t &).
  Request canStatus();

  /// @brief Отправлять SYNC (класс 0x39).
  /// @param cobId  COB-ID SYNC.
  /// @param period Период, мс; 0 — однократно.
  /// @param times  Число повторов; 0 — бесконечно. До 5 разных SYNC.
  Request sendSync(CobId cobId, milliseconds period = milliseconds{0}, std::uint32_t times = 0);

  /// @brief Устройство само опрашивает список PDO по RTR с периодом period
  /// (класс 0x23). 1..kMaxPdosPerPolling COB-ID.
  ///
  /// Пустой список — готовый запрос с Error::InvalidArgument.
  Request setPdoRemotePolling(const FixedArray<CobId, kMaxPdosPerPolling> &cobIds, milliseconds period);

  /// @brief Последние данные нескольких PDO одним запросом (класс 0x24).
  ///
  /// 1..kMaxPdosPerRead COB-ID. io.cobIds заполняет вызывающий до вызова;
  /// результаты — request.get(io).
  Request readPdos(PdoRead &io);

  /// @brief Приёмник асинхронных событий (BootUp, EMCY, NMT-error, ...).
  ///
  /// Вызывается из poll() после того, как мастер обновил статусы узлов;
  /// ctx передаётся в приёмник как есть. Необязателен.
  void setEventSink(EventSink sink, void *ctx);

  /// @brief Что мастер знает об узле (см. NodeStatus).
  ///
  /// Сбрасывается shutdown() и успешным removeNode()/removeAndResetNode().
  NodeStatus nodeStatus(NodeId id) const;

  /// @brief Один шаг обмена.
  /// @return Число доставленных событий.
  std::size_t poll();

  /// @brief Через сколько миллисекунд poll() нужно вызвать в следующий раз
  /// (keep-alive, таймауты запросов в полёте).
  /// @return milliseconds::max() — ничего не ждёт.
  milliseconds pollDueIn() {
    return channel.nextDueIn();
  }

  // --- отправка команд (ими пользуются Node / Pdo / SdoObject и пользователь) ---

  /// @brief Отправить команду от имени мастера.
  ///
  /// До start() — готовый запрос с Error::NotStarted.
  /// @param cmd    Класс команды.
  /// @param kind   Вид id в кадре.
  /// @param id     Node-id или COB-ID.
  /// @param params Параметры после id.
  /// @param matchId Id, по которому сопоставляется ответ, если он не совпадает
  ///                с id в кадре (класс COB-ID-овый, а в кадр идёт node-id).
  Request send(Cmd cmd, IdKind kind, std::uint16_t id, DataView params = DataView{},
               std::uint16_t matchId = Link::kMatchFrameId);

  /// @brief Уже завершённый запрос с ошибкой — ответ, когда команду отправить
  /// нельзя.
  Request reject(Error error, Cmd cmd);

  /// @brief Кадр класса COB-ID без ожидания ответа (Pdo::writeFast, remoteFast).
  /// @return false — порт не открыт или запись не удалась.
  bool sendUnconfirmed(Cmd cmd, std::uint16_t cobId, DataView params);

  /// @brief Кадр Cmd::InstallPdoList с параметрами mapping (класс 0x1C).
  Request installPdoFrame(NodeId node, const PdoMapping &m);

 private:
  static void onEventThunk(const Event &e, void *ctx);
  static void onRequestDoneThunk(Request &r, void *ctx);
  void onEvent(const Event &e);
  void onRequestDone(Request &r);

  Link &channel;
  std::array<NodeStatus, 128> nodes{};  // [1..127]; [0] не используется
  EventSink userEventSink = nullptr;
  void *userEventCtx = nullptr;
  bool isStarted = false;
  NodeId selfId{0};
  Error lastError = Error::None;
  Request startRequest;  // InitMaster в полёте: ждём в poll() (link == nullptr — ничего не ждём)
  EdsSequence edsSequence;  // цепочка configureFromEds
};

}  // namespace cpm

#endif  // CPM_MASTER_HPP
