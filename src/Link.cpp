//=========================================================================//
// КАНАЛ ЗАПРОС-ОТВЕТ (реализация)                                           //
//=========================================================================//
// Один poll() = один шаг обмена: чтение порта -> кадры -> запросы/события ->
// таймауты -> keep-alive. Порядок разбора кадра — onFrame; специфику
// отдельных классов (SDO-abort, флаг 0xFF «данных нет») см. specialize().
//
// Состояние каждого запроса лежит в Link::slots (запись RequestSlot);
// Request — только дескриптор «канал + слот», поэтому все изменения
// состояния идут через slots[i] / *r.slot.

#include "cpm/Link.hpp"

#include <array>

#include "cpm/ByteOrder.hpp"
#include "cpm/Frame.hpp"

namespace cpm {

namespace {

constexpr std::uint8_t kDevProcessing = 0x28;  // '(' — устройство выполняет команду
constexpr std::uint8_t kDevNoData = 0xFF;
constexpr std::uint8_t kKeepAliveTag = 0x40;
constexpr std::uint8_t kSegNextTag = 0x22;
constexpr std::uint8_t kSegFirstMarker = 0x41;  // 'A' в заголовке первого сегмента
constexpr std::uint8_t kStatusFlag = 0x80;      // старший бит класса — кадр-статус
constexpr std::uint8_t kAbortFlag = 0x80;       // старший бит флага в теле SDO — abort
constexpr std::uint8_t kBaseMask = 0x7F;

// Максимальное число чтений порта за один poll (по kPortReadBuf байт): без
// предела зацикленный ответ устройства не дал бы poll() вернуться.
constexpr std::size_t kMaxPortReads = 256;

// Рукопожатие (Master::start): "$00M\0" -> ответ, начинающийся с "!007565CPM".
constexpr std::array<std::uint8_t, 5> kHello{static_cast<std::uint8_t>('$'), static_cast<std::uint8_t>('0'),
                                             static_cast<std::uint8_t>('0'), static_cast<std::uint8_t>('M'), 0};
constexpr std::size_t kHandshakeReplyLen = 10;
constexpr std::array<std::uint8_t, kHandshakeReplyLen> kExpected{
    static_cast<std::uint8_t>('!'), static_cast<std::uint8_t>('0'), static_cast<std::uint8_t>('0'),
    static_cast<std::uint8_t>('7'), static_cast<std::uint8_t>('5'), static_cast<std::uint8_t>('6'),
    static_cast<std::uint8_t>('5'), static_cast<std::uint8_t>('C'), static_cast<std::uint8_t>('P'),
    static_cast<std::uint8_t>('M')};
constexpr std::int32_t kHandshakeTimeoutMs = 100;
constexpr std::int32_t kHandshakeSleepMs = 5;
constexpr std::size_t kHandshakeBufLen = 256;

// Заголовок сегментированного SDO-ответа: [0x10][node][x]['A'|0][ih][il][sub][total32]
constexpr std::size_t kSegHeaderLen = 11;
constexpr std::size_t kSegMarkerOffset = 3;
constexpr std::size_t kSegNodeOffset = 1;
constexpr std::size_t kSegTotalOffset = 7;
// Заголовок кадра-данных: {cls, id[, id_hi], x} — 3 байта для классов узлов, 4 для COB.
constexpr std::size_t kReplyHeaderNode = 3;
constexpr std::size_t kReplyHeaderCob = 4;
// Тело ответа SDO: [flag][idx_hi][idx_lo][sub][данные...]
constexpr std::size_t kSdoBodyHeader = 4;

bool elapsed(std::uint32_t now, std::uint32_t t0, std::int32_t interval) {
  return static_cast<std::int32_t>(now - t0) >= interval;  // корректно при переполнении счётчика
}

// Вмещается ли n байт, начиная с off.
bool fits(DataView d, std::size_t off, std::size_t n) {
  return off <= d.size() && d.size() - off >= n;
}

}  // namespace

bool hasEvt(EvtMask mask, std::uint8_t bits) {
  return (static_cast<std::uint8_t>(bits) & static_cast<std::uint8_t>(mask)) != 0;
}

//=========================================================================//
// Request                                                                  //
//=========================================================================//

Link::Request::State Link::Request::state() const {
  // Без слота (отказ до отправки) запрос завершён с исходом по его ошибке.
  return slot == nullptr ? outcomeOf(detachedError) : slot->state;
}

bool Link::Request::ready() const {
  return state() != State::Pending;
}

bool Link::Request::ok() const {
  return slot != nullptr && slot->state == State::Completed && slot->error == Error::None && slot->status == 0;
}

Error Link::Request::error() const {
  return slot == nullptr ? detachedError : slot->error;
}

std::uint8_t Link::Request::status() const {
  return slot == nullptr ? 0 : slot->status;
}

Cmd Link::Request::cmd() const {
  return slot == nullptr ? detachedCmd : slot->cmd;
}

DataView Link::Request::data() const {
  DataView result;
  if (slot != nullptr) {
    if (slot->sdoSlot < kSdoBufferCount) {
      result = DataView(link->sdoBuffers[slot->sdoSlot]);
    } else {
      result = DataView(slot->data);
    }
  }
  return result;
}

void Link::Request::cancel() {
  if (slot != nullptr && slot->state == State::Pending && link != nullptr) {
    link->sendCancelFrame(*this);
    link->finish(*this, 0, Error::Cancelled);
  }
}

void Link::Request::release() {
  if (link != nullptr && slot != nullptr) {
    if (slot->state == State::Pending) {
      cancel();
    }
    link->releaseSdoBuffer(*this);
    *slot = RequestSlot{};
    slot->state = State::Free;
  }
}

//=========================================================================//
// Link                                                                     //
//=========================================================================//

Link::Link(ISerialPort &portRef, IClock &clockRef, LinkOptions opts)
    : port(portRef),
      clock(clockRef),
      options(opts),
      keepAlivePeriodMs(static_cast<std::int32_t>(opts.keepAlivePeriod.count())),
      timeoutMs(static_cast<std::int32_t>(opts.timeout.count())),
      reader(&Link::onFrameThunk, this) {
  for (std::size_t i = 0; i < pool.size(); i++) {
    pool[i].link = this;
    pool[i].slot = &slots[i];
  }
}

Request Link::reject(Error error, Cmd cmd) {
  // Отказ без слота: дескриптор по значению, у каждого вызова свой.
  Request result;
  result.link = this;
  result.detachedError = error;
  result.detachedCmd = cmd;
  return result;
}

Request *Link::begin() {
  Request *result = nullptr;
  for (std::size_t i = 0; i < pool.size() && result == nullptr; i++) {
    if (slots[i].state == RequestState::Free) {
      result = &pool[i];
    }
  }
  if (result != nullptr) {
    RequestSlot &s = *result->slot;
    s = RequestSlot{};
    s.cmd = static_cast<Cmd>(0);  // класс 0 не сопоставляется ни с каким кадром
    s.sdoSlot = kNoSlot;
    s.manual = true;
    s.state = RequestState::Pending;
    s.sentAtMs = clock.nowMs();
    pendingRequests++;
  }
  return result;
}

void Link::complete(Request &r, Error error, std::uint8_t status) {
  if (r.slot != nullptr && r.slot->manual) {
    finish(r, status, error);
  }
}

bool Link::buildCancelFrame(Bytes &out, std::uint8_t cls, IdKind idKind, std::uint16_t id) {
  out.clear();
  // для классов 0x2B..0x2F, 0x3A, 0x3B..0x3F, 0x49 у оригинала кадра отмены нет
  const bool built = hasCancelFrame(cls);
  if (built) {
    Frame::cancel(out, cls, idKind, id);
  }
  return built;
}

bool Link::sendCancelFrame(const Request &r) {
  Bytes frame;
  const bool built = buildCancelFrame(frame, static_cast<std::uint8_t>(r.slot->cmd), r.slot->idKind, r.slot->id);
  return built && writePort(DataView(frame));
}

bool Link::writeRaw(DataView frame) {
  return port.isOpen() && writePort(frame);
}

Error Link::handshake() {
  // "$00M\0" -> ответ, начинающийся с "!007565CPM". Единственное место, где
  // время движется внутри библиотеки: ждём до kHandshakeTimeoutMs с шагом
  // kHandshakeSleepMs. Остаток рукопожатия в порту потом пропустит FrameReader.
  Error result = Error::PortClosed;
  if (writeRaw(DataView(kHello))) {
    std::array<std::uint8_t, kHandshakeReplyLen> reply{};
    std::size_t replyLen = 0;
    bool matched = false;
    const std::uint32_t deadline = clock.nowMs() + static_cast<std::uint32_t>(kHandshakeTimeoutMs);
    std::array<std::uint8_t, kHandshakeBufLen> buf{};
    bool waiting = true;
    while (waiting) {
      const std::size_t n = port.read(buf.data(), buf.size());
      traceIncoming(DataView(buf.data(), n));
      if (n > 0) {
        // Пришло что-то другое — первых 10 байт не хватило для совпадения.
        for (std::size_t i = 0; i < n && replyLen < reply.size(); i++) {
          reply[replyLen] = buf[i];
          replyLen++;
        }
        matched = replyLen == reply.size() && DataView(reply) == DataView(kExpected);
      }
      if (matched) {
        waiting = false;
      } else if (elapsed(clock.nowMs(), deadline, 0)) {
        waiting = false;
      }
      if (waiting) {
        clock.sleepFor(milliseconds{kHandshakeSleepMs});
      }
    }
    result = matched ? Error::None : Error::HandshakeFailed;
  }
  return result;
}

Request Link::send(Cmd cmd, IdKind idKind, std::uint16_t id, DataView params, std::uint16_t matchId) {
  Request result;
  Bytes frame;
  Request *free = nullptr;
  if (!port.isOpen()) {
    result = reject(Error::PortClosed, cmd);
  } else if (!Frame::command(frame, static_cast<std::uint8_t>(cmd), idKind, id, params)) {
    result = reject(Error::LimitExceeded, cmd);
  } else {
    for (std::size_t i = 0; i < pool.size() && free == nullptr; i++) {
      if (slots[i].state == RequestState::Free) {
        free = &pool[i];
      }
    }
    if (free == nullptr) {
      result = reject(Error::PoolExhausted, cmd);
    } else {
      RequestSlot &s = *free->slot;
      s = RequestSlot{};
      s.cmd = cmd;
      s.id = matchId == kMatchFrameId ? id : matchId;
      s.idKind = idKind;
      s.sdoSlot = kNoSlot;
      s.state = RequestState::Pending;
      s.sentAtMs = clock.nowMs();
      pendingRequests++;

      Error sendError = Error::None;
      if (!writePort(DataView(frame))) {
        sendError = Error::SendFailed;
      } else if (options.cancelAfterSend && hasCancelFrame(static_cast<std::uint8_t>(cmd))) {
        // [особенность оригинала] кадр отмены сразу после команды; обязательность
        // для прошивки не проверена — отключается LinkOptions::cancelAfterSend.
        if (!sendCancelFrame(*free)) {
          sendError = Error::SendFailed;
        }
      }
      if (sendError != Error::None) {
        finish(*free, 0, sendError);
      }
      result = *free;
    }
  }
  return result;
}

void Link::finish(Request &r, std::uint8_t status, Error error) {
  if (r.slot != nullptr && r.slot->state == RequestState::Pending) {
    RequestSlot &s = *r.slot;
    s.status = status;
    s.error = error;
    s.state = outcomeOf(error);
    pendingRequests--;
    if (observer != nullptr) {
      observer(r, observerCtx);
    }
  }
}

void Link::abortAll(Error error) {
  for (std::size_t i = 0; i < pool.size(); i++) {
    if (slots[i].state == RequestState::Pending) {
      finish(pool[i], 0, error);
    }
  }
}

std::size_t Link::pendingCount() const {
  return pendingRequests;
}

void Link::setTracer(ITracer *t) {
  tracer = t;
}

bool Link::writePort(DataView frame) {
  if (tracer != nullptr) {
    tracer->onFrame(true, frame);
  }
  return port.write(frame);
}

void Link::traceIncoming(DataView bytes) {
  if (tracer != nullptr && !bytes.empty()) {
    tracer->onFrame(false, bytes);
  }
}

void Link::setRequestObserver(RequestObserver obs, void *ctx) {
  observer = obs;
  observerCtx = ctx;
}

void Link::setEventSink(EventSink sink, void *ctx) {
  eventSink = sink;
  eventCtx = ctx;
}

void Link::setKeepAliveEnabled(bool enabled) {
  keepAliveOn = enabled;
  lastKeepAliveMs = clock.nowMs();
}

bool Link::keepAliveEnabled() const {
  return keepAliveOn;
}

std::size_t Link::portReads() {
  std::array<std::uint8_t, kPortReadBuf> buf{};
  std::size_t total = 0;
  bool reading = true;
  for (std::size_t i = 0; i < kMaxPortReads && reading; i++) {
    const std::size_t n = port.read(buf.data(), buf.size());
    traceIncoming(DataView(buf.data(), n));
    if (n == 0) {
      reading = false;
    } else {
      reader.feed(DataView(buf.data(), n));
      total += n;
    }
  }
  return total;
}

std::size_t Link::poll() {
  eventsDelivered = 0;
  if (!polling && port.isOpen()) {
    polling = true;

    portReads();
    checkTimeouts();

    if (keepAliveOn && options.keepAlive && elapsed(clock.nowMs(), lastKeepAliveMs, keepAlivePeriodMs)) {
      Bytes keepAlive;
      Frame::tagOnly(keepAlive, kKeepAliveTag);
      static_cast<void>(writePort(DataView(keepAlive)));  // ответа не ожидается, результат не проверяется
      lastKeepAliveMs = clock.nowMs();
    }

    polling = false;
  }
  return eventsDelivered;
}

void Link::checkTimeouts() {
  const std::uint32_t now = clock.nowMs();
  for (std::size_t i = 0; i < pool.size(); i++) {
    if (!slots[i].manual && slots[i].state == RequestState::Pending && elapsed(now, slots[i].sentAtMs, timeoutMs)) {
      finish(pool[i], 0, Error::Timeout);
    }
  }
}

milliseconds Link::nextDueIn() {
  const std::uint32_t now = clock.nowMs();
  std::int64_t best = milliseconds::max().count();
  if (keepAliveOn && options.keepAlive) {
    // переполнение счётчика не мешает: разность берётся в int32, как в elapsed()
    const std::int64_t left =
        static_cast<std::int64_t>(keepAlivePeriodMs) - static_cast<std::int32_t>(now - lastKeepAliveMs);
    if (left < best) {
      best = left;
    }
  }
  for (std::size_t i = 0; i < pool.size(); i++) {
    if (!slots[i].manual && slots[i].state == RequestState::Pending) {
      const std::int64_t left = static_cast<std::int64_t>(timeoutMs) - static_cast<std::int32_t>(now - slots[i].sentAtMs);
      if (left < best) {
        best = left;
      }
    }
  }
  if (best < 0) {
    best = 0;
  }
  return milliseconds{best};
}

// Link делает это сам, чтобы Request::data() для SDO/PDO/EMCY уже означало
// «данные объекта», а флаги «нет данных»/abort становились Error.
Error Link::specialize(Request &r, ReplyForm form, DataView body) {
  Error result = Error::None;
  RequestSlot &s = *r.slot;
  s.data.clear();
  switch (form) {
    case ReplyForm::Sdo:
    case ReplyForm::SegmentedSdo: {
      if (!body.empty()) {
        if ((body[0] & kAbortFlag) != 0) {
          // SDO abort: 4-байтный код после индекса и сабиндекса (короткое тело — код пуст)
          const std::size_t k = body.size() >= 8 ? 4 : body.size() >= kSdoBodyHeader ? body.size() - kSdoBodyHeader : 0;
          static_cast<void>(assignView(s.data, body.slice(kSdoBodyHeader, k)));
          result = Error::Aborted;
        } else if (form == ReplyForm::SegmentedSdo && body.size() >= kSdoBodyHeader) {
          // отрезать [flag][idx_hi][idx_lo][sub]
          static_cast<void>(assignView(s.data, body.slice(kSdoBodyHeader, body.size() - kSdoBodyHeader)));
        }
        // тело ответа на запись не возвращается
      }
      break;
    }

    case ReplyForm::NoDataFlag: {
      if (!body.empty()) {
        if (body[0] == kDevNoData) {
          result = Error::NoData;
        } else {
          static_cast<void>(assignView(s.data, body.slice(1, body.size() - 1)));  // [IsNew][данные] -> данные
        }
      }
      break;
    }

    default:
      static_cast<void>(assignView(s.data, body));
      break;
  }
  return result;
}

std::size_t Link::acquireSdoBuffer() {
  std::size_t result = kNoSlot;
  for (std::size_t i = 0; i < kSdoBufferCount && result == kNoSlot; i++) {
    if (!sdoBusy[i]) {
      result = i;
      sdoBusy[i] = true;
    }
  }
  return result;
}

void Link::releaseSdoBuffer(Request &r) {
  if (r.slot != nullptr && r.slot->sdoSlot < kSdoBufferCount) {
    sdoBusy[r.slot->sdoSlot] = false;
    r.slot->sdoSlot = kNoSlot;
  }
}

void Link::onSegmentedSdo(Request &r, DataView payload) {
  Error error = Error::None;
  bool done = false;
  if (payload.size() < kSegHeaderLen) {
    error = Error::BadReply;
  } else {
    RequestSlot &s = *r.slot;
    const std::uint8_t marker = payload[kSegMarkerOffset];
    const std::uint8_t node = payload[kSegNodeOffset];
    const std::uint32_t total = getLe32(payload, kSegTotalOffset);
    const DataView seg = payload.slice(kSegHeaderLen, payload.size() - kSegHeaderLen);

    if (marker == kSegFirstMarker) {  // первый сегмент: начать накопление заново
      releaseSdoBuffer(r);
      s.total = total;
      if (total > kSdoDataMax) {
        error = Error::LimitExceeded;
      } else {
        s.sdoSlot = acquireSdoBuffer();
        if (s.sdoSlot == kNoSlot) {
          error = Error::Busy;  // уже kSdoBufferCount сегментированных чтений в полёте
        } else {
          sdoBuffers[s.sdoSlot].clear();
        }
      }
    } else if (s.sdoSlot == kNoSlot) {  // продолжение без начала
      error = Error::BadReply;
    }

    if (error == Error::None) {
      FixedArray<std::uint8_t, kSdoDataMax> &buffer = sdoBuffers[s.sdoSlot];
      if (seg.size() > s.total - buffer.size()) {
        error = Error::BadReply;  // больше заявленного
      } else {
        for (std::size_t i = 0; i < seg.size(); i++) {
          buffer.push_back(seg[i]);
        }
        if (buffer.size() >= s.total) {
          done = true;
        } else {
          // запрос следующего сегмента: {':',2,0x22,node}
          Bytes next;
          Frame::command(next, kSegNextTag, IdKind::Node, node, DataView());
          if (!writePort(DataView(next))) {
            error = Error::SendFailed;
          }
        }
      }
    }
  }
  if (done || error != Error::None) {
    finish(r, 0, error);
  }
}

void Link::emitEvent(const Event &e) {
  if (eventSink != nullptr) {
    eventSink(e, eventCtx);
    eventsDelivered++;
  }
}

void Link::handleEvent(DataView payload) {
  if (payload.size() >= 4 && eventSink != nullptr) {
    const std::uint8_t mask = payload[3];
    std::size_t off = 4;
    // Полей «нет данных» у событий не бывает: недособранный кадр обрезается.
    bool intact = true;
    Event e;

    if (hasEvt(EvtMask::BootUp, mask)) {
      if (fits(payload, off, 1)) {
        e = Event{};
        e.kind = EventKind::BootUp;
        e.node = NodeId{payload[off]};
        emitEvent(e);
        off += 1;
      } else {
        intact = false;
      }
    }
    if (intact && hasEvt(EvtMask::Emcy, mask)) {
      if (fits(payload, off, 9)) {
        e = Event{};
        e.kind = EventKind::Emcy;
        e.node = NodeId{payload[off]};
        static_cast<void>(assignView(e.data, payload.slice(off + 1, 8)));
        emitEvent(e);
        off += 9;
      } else {
        intact = false;
      }
    }
    if (intact && hasEvt(EvtMask::NmtError, mask)) {
      if (fits(payload, off, 2)) {
        e = Event{};
        e.kind = EventKind::NmtError;
        e.node = NodeId{payload[off]};
        e.mode = payload[off + 1];
        emitEvent(e);
        off += 2;
      } else {
        intact = false;
      }
    }
    if (intact && hasEvt(EvtMask::ReadSdo, mask)) {
      if (fits(payload, off, 4)) {
        e = Event{};
        e.kind = EventKind::SdoRead;
        e.index = getLe16(payload, off + 1);  // [pad][idx16][sub]
        e.sub = payload[off + 3];
        emitEvent(e);
        off += 4;
      } else {
        intact = false;
      }
    }
    if (intact && hasEvt(EvtMask::WriteSdo, mask)) {
      if (fits(payload, off, 1)) {
        const std::size_t l = payload[off];  // длина поля, включая заголовок [x][idx16][sub]
        if (fits(payload, off, l + 1)) {
          e = Event{};
          e.kind = EventKind::SdoWrite;
          if (l >= kSdoBodyHeader) {
            e.index = getLe16(payload, off + 2);
            e.sub = payload[off + kSdoBodyHeader];
            static_cast<void>(assignView(e.data, payload.slice(off + 5, l - kSdoBodyHeader)));
          }
          emitEvent(e);
          off += 1 + l;
        } else {
          intact = false;
        }
      } else {
        intact = false;
      }
    }
    if (intact && hasEvt(EvtMask::RemotePdo, mask)) {
      if (fits(payload, off, 2)) {
        e = Event{};
        e.kind = EventKind::RemotePdo;
        e.cobId = CobId{getLe16(payload, off)};
        emitEvent(e);
        off += 2;
      } else {
        intact = false;
      }
    }
    if (intact && hasEvt(EvtMask::RxPdo, mask)) {
      if (fits(payload, off, 3)) {
        const std::size_t l = payload[off + 2];
        if (fits(payload, off, l + 3)) {
          e = Event{};
          e.kind = EventKind::RxPdo;
          e.cobId = CobId{getLe16(payload, off)};
          static_cast<void>(assignView(e.data, payload.slice(off + 3, l)));
          emitEvent(e);
        }
      }
    }
  }
}

void Link::handleReply(DataView payload, std::uint8_t base) {
  std::uint16_t frameId = 0;
  if (isCobClass(base) && payload.size() >= 3) {
    frameId = getLe16(payload, 1);
  } else if (payload.size() >= 2) {
    frameId = payload[1];
  }

  // Сопоставление: точное совпадение id; иначе — единственный запрос класса.
  Request *byId = nullptr;
  Request *onlyOne = nullptr;
  std::size_t sameClass = 0;
  for (std::size_t i = 0; i < pool.size(); i++) {
    if (slots[i].state == RequestState::Pending && static_cast<std::uint8_t>(slots[i].cmd) == base) {
      sameClass++;
      if (slots[i].id == frameId && byId == nullptr) {
        byId = &pool[i];
      }
      if (sameClass == 1) {
        onlyOne = &pool[i];
      }
    }
  }
  Request *r = nullptr;
  if (byId != nullptr) {
    r = byId;
  } else if (sameClass == 1) {
    r = onlyOne;
  }

  if (r != nullptr) {  // иначе ответ без запроса (поздний или чужой) — отбрасывается
    const ReplyForm form = replyForm(base);
    const bool statusFrame = (payload[0] & kStatusFlag) != 0;
    const bool segmented = form == ReplyForm::SegmentedSdo && payload.size() > kSegMarkerOffset &&
                           (payload[kSegMarkerOffset] == kSegFirstMarker || payload[kSegMarkerOffset] == 0);
    const std::size_t header = isCobClass(base) ? kReplyHeaderCob : kReplyHeaderNode;
    if (statusFrame) {
      const std::uint8_t st = payload[payload.size() - 1];
      if (st == kDevProcessing) {
        // '(' — устройство ещё выполняет; оригинал шлёт отмену и ждёт дальше
        if (options.cancelOnProcessing) {
          static_cast<void>(sendCancelFrame(*r));
        }
      } else {
        finish(*r, st, Error::None);
      }
    } else if (segmented) {
      onSegmentedSdo(*r, payload);
    } else if (payload.size() < header) {
      finish(*r, 0, Error::BadReply);
    } else {
      const Error error = specialize(*r, form, payload.slice(header, payload.size() - header));
      finish(*r, 0, error);
    }
  }
}

void Link::onFrame(DataView payload) {
  if (!payload.empty()) {
    const std::uint8_t base = static_cast<std::uint8_t>(payload[0] & kBaseMask);
    if (base == kEventClass) {
      handleEvent(payload);
    } else if (base != 0) {
      handleReply(payload, base);
    }
  }
}

void Link::onFrameThunk(DataView payload, void *ctx) {
  static_cast<Link *>(ctx)->onFrame(payload);
}

}  // namespace cpm
