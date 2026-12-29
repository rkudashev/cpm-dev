#ifndef CPM_LINK_HPP
#define CPM_LINK_HPP

//=========================================================================//
// КАНАЛ ЗАПРОС-ОТВЕТ (УРОВЕНЬ 2)                                           //
//=========================================================================//
// Единственное место, где ходит время: poll() читает порт, собирает кадры,
// раскладывает ответы по запросам, порождает события, шлёт keep-alive и
// запрос следующего сегмента SDO, закрывает просроченные запросы. Внутренних
// потоков нет — poll() вызывает владелец (Master::poll).
//
// Сопоставление ответа запросу: по классу команды; если по этому классу
// несколько запросов в полёте — по id (node-id или COB-ID). Когда запрос
// один, id ответа не проверяется (так уходят особенности оригинала с
// командами 0x05/0x07, у которых запись адресовалась по node-id мастера).
//
// Два служебных кадра, обязательность которых для прошивки не проверена,
// управляются LinkOptions и по умолчанию повторяют оригинал.
//
// Память: kPoolSize дескрипторов и kSdoBufferCount буферов по kSdoDataMax —
// все внутри объекта Link (для стека это ~40 КиБ; при тесном стеке разместить
// статически).

#include <array>
#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Error.hpp"
#include "cpm/Event.hpp"
#include "cpm/FrameReader.hpp"
#include "cpm/Frame.hpp"
#include "cpm/IClock.hpp"
#include "cpm/ISerialPort.hpp"
#include "cpm/ITracer.hpp"
#include "cpm/Types.hpp"

namespace cpm {

struct LinkOptions {
  // Кадр отмены сразу после каждой команды (оригинал шлёт всегда).
  bool cancelAfterSend = true;
  // Кадр отмены, когда устройство ответило статусом 0x28 «выполняю».
  bool cancelOnProcessing = true;
  // Keep-alive ':' 01 40 каждые keepAlivePeriod (включается Master::start).
  bool keepAlive = true;
  milliseconds keepAlivePeriod{5};
  // Таймаут ожидания ответа, считается от отправки.
  milliseconds timeout{1000};
};

class Link {
 public:
  static constexpr std::size_t kNoSlot = kSdoBufferCount + 1;

  // Исход запроса. Пока идёт обмен — Pending; после — одно из четырёх:
  // Completed (устройство ответило; слово статуса — отдельно, status()),
  // Failed (ошибка библиотеки или отказ устройства без ответа), Cancelled
  // (отменён пользователем, shutdown или закрытием канала), TimedOut.
  enum class RequestState : std::uint8_t {
    Free,
    Pending,
    Completed,
    Failed,
    Cancelled,
    TimedOut
  };

  // Во что превращается запрос, завершённый с данной ошибкой.
  static constexpr RequestState outcomeOf(Error error) {
    RequestState result = RequestState::Failed;
    if (error == Error::None) {
      result = RequestState::Completed;
    } else if (error == Error::Cancelled) {
      result = RequestState::Cancelled;
    } else if (error == Error::Timeout) {
      result = RequestState::TimedOut;
    }
    return result;
  }

  // Состояние одного обмена «команда -> ответ» — запись без инвариантов:
  // все члены открыты, изменяет их только Link. Заменяет записи ожидания
  // оригинала (ReqRec + таблицы ReqTable) и коды CPM_Wait / CPM_Processing.
  struct Request;

  struct RequestSlot {
    RequestState state = RequestState::Free;
    Error error = Error::None;
    std::uint8_t status = 0;  // байт статуса устройства
    Cmd cmd = Cmd::Shutdown;
    std::uint16_t id = 0;  // id сопоставления (node-id или COB-ID)
    IdKind idKind = IdKind::None;
    std::uint32_t sentAtMs = 0;
    Bytes data;               // тело ответа (кроме сегментированного SDO)
    std::uint32_t total = 0;  // ожидаемый размер сегментированного ответа
    std::size_t sdoSlot = 0;  // буфер сегментированного SDO (kNoSlot — не сегментированный)
    bool manual = false;  // создан begin(): без таймаута, ответы не сопоставляются
  };

  // Дескриптор запроса для пользователя: канал + слот. Состояние запроса
  // читается здесь, а не повторным вызовом функции API.
  //
  // Дескриптор по значению (два указателя + код отказа): методы фасада
  // возвращают его копией. Жизненный цикл: Link::send() занимает свободный
  // дескриптор из пула -> Pending -> Done (ошибка и статус — поля) ->
  // release() возвращает в пул. Отказ до отправки (порт закрыт, пул занят,
  // лимит кадра, не стартовано) — дескриптор без слота: сразу ready(),
  // ошибка и команда — в его собственных полях; release() ничего не делает.
  // Копия разделяет слот с оригиналом: release() любой копии освобождает его.
  // Пока Link жив, слоты в пуле не перемещаются.
  struct Request {
    using State = Link::RequestState;

    Link *link = nullptr;
    RequestSlot *slot = nullptr;  // nullptr — отказ без слота
    Error detachedError = Error::None;
    Cmd detachedCmd = Cmd::Shutdown;

    // Pending, пока идёт обмен; затем Completed / Failed / Cancelled /
    // TimedOut (см. RequestState); Free — слот уже освобождён release().
    // Отказ без слота — сразу исход по его ошибке.
    State state() const;
    bool ready() const;
    // Ответ получен, библиотечных ошибок нет и устройство вернуло статус 0.
    bool ok() const;
    Error error() const;
    // Байт статуса устройства (0 = успех); имеет смысл при error() == Error::None.
    std::uint8_t status() const;
    Cmd cmd() const;

    // Данные ответа. Для большинства команд — тело после заголовка кадра;
    // для SDO-чтения — данные объекта без флага/индекса (см. SdoObject), в
    // том числе собранные сегменты (буфер kSdoDataMax внутри Link).
    // При SDO-abort здесь 4 байта кода abort.
    DataView data() const;

    // Результат готового запроса (определение — в cpm/Decode.hpp): false —
    // запрос не ok() либо ответ короткий или неверный, out тогда не меняется.
    // Допустимо вызывать после ready().
    template <typename T>
    bool get(T &out) const;

    // Отменить: послать кадр отмены (если у класса он есть) и завершить с
    // Error::Cancelled. Готовый запрос не меняет.
    void cancel();

    // Вернуть слот в пул (Pending-запрос предварительно отменяется). Для отказа без
    // слота и после повторного вызова — ничего не делает; после release()
    // state() == Free, данные недоступны.
    void release();
  };

  explicit Link(ISerialPort &port, IClock &clock, LinkOptions options = LinkOptions{});

  ~Link() = default;

  Link(const Link &) = delete;
  Link &operator=(const Link &) = delete;
  Link(Link &&) = delete;
  Link &operator=(Link &&) = delete;

  static constexpr std::uint16_t kMatchFrameId = 0xFFFF;

  // Отправить команду {':', LEN, cls, id, params} и занять дескриптор. Не
  // блокирует; результат — по значению. При закрытом порте, исчерпанном пуле
  // или лимите кадра — готовый запрос без слота с соответствующей error().
  // matchId отличает id сопоставления от id в кадре (нужно, когда класс
  // COB-ID-овый, а в кадр идёт node-id).
  Request send(Cmd cmd, IdKind idKind, std::uint16_t id, DataView params = DataView{},
               std::uint16_t matchId = kMatchFrameId);

  // Уже готовый запрос с ошибкой — ответ, когда команду отправить нельзя.
  Request reject(Error error, Cmd cmd = Cmd::Shutdown);

  // Записать кадр целиком (без записи ожидания): рукопожатие, 0x03, 0x60...
  bool writeRaw(DataView frame);

  // Один шаг обмена. Возвращает число событий, переданных в EventSink.
  // Читать порт и разбирать ответы — здесь; вызвать не реже keepAlivePeriod.
  std::size_t poll();

  // Через сколько миллисекунд нужно вызвать poll() в следующий раз: ближайший
  // из сроков — keep-alive и таймауты запросов в полёте. Ничего не ждёт —
  // milliseconds::max(). 0 — пора сразу.
  milliseconds nextDueIn();

  void setEventSink(EventSink sink, void *ctx);

  // Наблюдатель завершения: вызывается из poll() для каждого запроса,
  // получившего исход (кроме отказов без слота) — сразу после смены состояния,
  // пока данные ответа доступны. Нужен слою, который ведёт своё состояние по
  // ответам (Master — статус узлов). Внутри допустимо читать request.
  using RequestObserver = void (*)(Request &request, void *ctx);
  void setRequestObserver(RequestObserver observer, void *ctx);

  // Трассировка линии: всё, что канал пишет в порт и читает из него (в байтах,
  // до сборки кадров). nullptr — выключено (по умолчанию).
  void setTracer(ITracer *tracer);
  void setKeepAliveEnabled(bool enabled);
  bool keepAliveEnabled() const;

  // Число запросов в состоянии Pending.
  std::size_t pendingCount() const;

  // Завершить все запросы с ошибкой (закрытие порта, shutdown).
  void abortAll(Error error);

  // Запрос «извне протокола»: Pending без команды, таймаута и сопоставления.
  // Используется составными операциями (configureFromEds). nullptr — пул занят.
  Request *begin();

  // Завершить запрос begin() с кодом ошибки и/или статусом устройства.
  void complete(Request &r, Error error, std::uint8_t status = 0);

  // Уже завершённый запрос с ошибкой — ответ, когда команду отправить нельзя.
  // Кадр отмены для класса/идентификатора. false — у класса нет кадра отмены.
  static bool buildCancelFrame(Bytes &out, std::uint8_t cls, IdKind idKind, std::uint16_t id);

  // Рукопожатие "$00M" -> "!007565CPM" перед InitMaster. Синхронно: ждёт ответ
  // до ~100 мс (шагами по 5 мс через IClock). PortClosed — порт не открыт;
  // HandshakeFailed — ответа нет. Остаток ответа в порту пропустит сборщик кадров.
  Error handshake();

 private:
  void onFrame(DataView payload);
  void handleReply(DataView payload, std::uint8_t base);
  void onSegmentedSdo(Request &r, DataView payload);
  // Разбор тела ответа по его форме (Aborted/NoData); сама форма — replyForm().
  Error specialize(Request &r, ReplyForm form, DataView body);
  void handleEvent(DataView payload);
  void emitEvent(const Event &e);
  void checkTimeouts();
  void finish(Request &r, std::uint8_t status, Error error);
  bool sendCancelFrame(const Request &r);
  std::size_t portReads();
  // Единственные точки обращения к порту: запись с трассировкой и трассировка
  // прочитанного.
  bool writePort(DataView frame);
  void traceIncoming(DataView bytes);
  // Буферы сегментированных SDO: занять (kNoSlot — все заняты) / освободить.
  std::size_t acquireSdoBuffer();
  void releaseSdoBuffer(Request &r);
  static void onFrameThunk(DataView payload, void *ctx);

  ISerialPort &port;
  IClock &clock;
  LinkOptions options;
  std::int32_t keepAlivePeriodMs;
  std::int32_t timeoutMs;

  std::array<RequestSlot, kPoolSize> slots;
  std::array<Request, kPoolSize> pool;
  std::size_t pendingRequests = 0;

  std::array<FixedArray<std::uint8_t, kSdoDataMax>, kSdoBufferCount> sdoBuffers;
  bool sdoBusy[kSdoBufferCount] = {};

  FrameReader reader;
  EventSink eventSink = nullptr;
  void *eventCtx = nullptr;
  RequestObserver observer = nullptr;
  void *observerCtx = nullptr;
  std::size_t eventsDelivered = 0;

  ITracer *tracer = nullptr;
  bool keepAliveOn = false;
  std::uint32_t lastKeepAliveMs = 0;
  bool polling = false;  // повторный вход в poll() из приёмника событий
};

// Дескриптор запроса — часть канала; для фасада и пользователя — cpm::Request.
using Request = Link::Request;

}  // namespace cpm

#endif  // CPM_LINK_HPP
