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

  enum class RequestState : std::uint8_t {
    Free,
    Pending,
    Done
  };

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
    void (*completion)(Request &request, void *ctx) = nullptr;  // колбэк завершения
    void *completionCtx = nullptr;
  };

  // Дескриптор запроса для пользователя: канал + слот. Состояние запроса
  // читается здесь, а не повторным вызовом функции API.
  //
  // Жизненный цикл: Link::send() занимает свободный дескриптор из пула ->
  // Pending -> Done (ошибка и статус — поля) -> release() возвращает в пул.
  // Ссылка на Request действительна до release(); дескрипторы в пуле не
  // перемещаются в памяти, пока жив Link.
  struct Request {
    // Вызывается один раз из poll() при переходе в Done. Внутри допустимо
    // отправлять новые запросы; вызывать poll() из колбэка не нужно (он и так
    // внутри poll) — повторный вход игнорируется. ctx — указатель, переданный
    // в setCompletion (обычно — выходной параметр метода фасада).
    using Completion = void (*)(Request &request, void *ctx);
    using State = Link::RequestState;

    Link *link = nullptr;
    RequestSlot *slot = nullptr;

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

    void setCompletion(Completion fn, void *ctx);

    // Отменить: послать кадр отмены (если у класса он есть) и завершить с
    // Error::Cancelled. Готовый запрос не меняет.
    void cancel();

    // Вернуть дескриптор в пул. После этого ссылка недействительна.
    void release();
  };

  explicit Link(ISerialPort &port, IClock &clock, LinkOptions options = LinkOptions{});

  ~Link() = default;

  Link(const Link &) = delete;
  Link &operator=(const Link &) = delete;
  Link(Link &&) = delete;
  Link &operator=(Link &&) = delete;

  static constexpr std::uint16_t kMatchFrameId = 0xFFFF;

  // Отправить команду {':', LEN, cls, id, params} и занять дескриптор.
  // При ошибке записи или исчерпанном пуле возвращается уже готовый запрос с
  // соответствующей error(). Не блокирует. matchId отличает id сопоставления
  // от id в кадре (нужно, когда класс COB-ID-овый, а в кадр идёт node-id).
  Request &send(Cmd cmd, IdKind idKind, std::uint16_t id, DataView params = DataView{},
                std::uint16_t matchId = kMatchFrameId);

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
  Request &reject(Error error, Cmd cmd = Cmd::Shutdown);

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
  RequestSlot rejectedSlot;  // слот reject(): вне пула, release() ничего не делает
  Request rejected;          // ответ send() при исчерпанном пуле / ошибке записи
  std::size_t pendingRequests = 0;

  std::array<FixedArray<std::uint8_t, kSdoDataMax>, kSdoBufferCount> sdoBuffers;
  bool sdoBusy[kSdoBufferCount] = {};

  FrameReader reader;
  EventSink eventSink = nullptr;
  void *eventCtx = nullptr;
  std::size_t eventsDelivered = 0;

  bool keepAliveOn = false;
  std::uint32_t lastKeepAliveMs = 0;
  bool polling = false;  // повторный вход в poll() из колбэка
};

// Дескриптор запроса — часть канала; для фасада и пользователя — cpm::Request.
using Request = Link::Request;

}  // namespace cpm

#endif  // CPM_LINK_HPP
