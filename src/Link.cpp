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

namespace cpm {

namespace {

constexpr std::uint8_t kFrameMark = 0x3A;
constexpr std::uint8_t kDevProcessing = 0x28;  // '(' — устройство выполняет команду
constexpr std::uint8_t kDevNoData = 0xFF;
constexpr std::uint8_t kKeepAliveTag = 0x40;
constexpr std::uint8_t kCancelTag = 0x60;
constexpr std::uint8_t kSegNextTag = 0x22;
constexpr std::uint8_t kSegFirstMarker = 0x41;  // 'A' в заголовке первого сегмента
constexpr std::uint8_t kStatusFlag = 0x80;      // старший бит класса — кадр-статус
constexpr std::uint8_t kAbortFlag = 0x80;       // старший бит флага в теле SDO — abort
constexpr std::uint8_t kBaseMask = 0x7F;

// Максимальное число чтений порта за один poll (по kPortReadBuf байт): без
// предела зацикленный ответ устройства не дал бы poll() вернуться.
constexpr std::size_t kMaxPortReads = 256;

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

std::uint8_t lowByte(std::uint16_t v) {
  return static_cast<std::uint8_t>(v);
}

std::uint8_t highByte(std::uint16_t v) {
  return static_cast<std::uint8_t>(v >> 8u);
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
  return slot == nullptr ? State::Free : slot->state;
}

bool Link::Request::ready() const {
  return state() != State::Pending;
}

bool Link::Request::ok() const {
  return slot != nullptr && slot->state == State::Done && slot->error == Error::None && slot->status == 0;
}

Error Link::Request::error() const {
  return slot == nullptr ? Error::None : slot->error;
}

std::uint8_t Link::Request::status() const {
  return slot == nullptr ? 0 : slot->status;
}

Cmd Link::Request::cmd() const {
  return slot == nullptr ? Cmd::Shutdown : slot->cmd;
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

void Link::Request::setCompletion(Completion fn, void *ctx) {
  if (slot != nullptr) {
    slot->completion = fn;
    slot->completionCtx = ctx;
    if (slot->state != State::Pending && slot->completion != nullptr) {
      const Completion call = slot->completion;
      void *callCtx = slot->completionCtx;
      call(*this, callCtx);
    }
  }
}

void Link::Request::cancel() {
  if (slot != nullptr && slot->state == State::Pending && link != nullptr) {
    link->sendCancelFrame(*this);
    link->finish(*this, 0, Error::Cancelled);
  }
}

void Link::Request::release() {
  if (link != nullptr && slot != nullptr && slot != &link->rejectedSlot) {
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
  rejected.link = this;
  rejected.slot = &rejectedSlot;
}

Request &Link::reject(Error error, Cmd cmd) {
  rejectedSlot = RequestSlot{};
  rejectedSlot.state = RequestState::Done;
  rejectedSlot.error = error;
  rejectedSlot.cmd = cmd;
  return rejected;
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
  // Форма кадра отмены определяется классом, а не id команды: у COB-ID-классов
  // он всегда 4-байтный (DynamicPDO 0x33 идёт в кадре с node-id, отменяется по COB-ID).
  const bool cob = idKind == IdKind::Cob || isCobClass(cls);
  const bool node = idKind == IdKind::Node || idKind == IdKind::None;
  bool built = false;
  if (hasCancelFrame(cls) && cob) {
    out.push_back(kFrameMark);
    out.push_back(4);
    out.push_back(kCancelTag);
    out.push_back(cls);
    out.push_back(lowByte(id));
    out.push_back(highByte(id));
    built = true;
  } else if (hasCancelFrame(cls) && node) {
    out.push_back(kFrameMark);
    out.push_back(3);
    out.push_back(kCancelTag);
    out.push_back(cls);
    out.push_back(lowByte(id));
    built = true;
  }
  // иначе (0x2B..0x2F, 0x3A, 0x3B..0x3F, 0x49) у оригинала кадра отмены нет
  return built;
}

bool Link::sendCancelFrame(const Request &r) {
  Bytes frame;
  const bool built = buildCancelFrame(frame, static_cast<std::uint8_t>(r.slot->cmd), r.slot->idKind, r.slot->id);
  return built && port.write(DataView(frame));
}

bool Link::writeRaw(DataView frame) {
  return port.isOpen() && port.write(frame);
}

Request &Link::send(Cmd cmd, IdKind idKind, std::uint16_t id, DataView params, std::uint16_t matchId) {
  const std::size_t idBytes = static_cast<std::size_t>(idKind);
  Request *result = nullptr;
  if (!port.isOpen()) {
    result = &reject(Error::PortClosed, cmd);
  } else if (params.size() + idBytes + 1 > kFramePayloadMax) {
    result = &reject(Error::LimitExceeded, cmd);
  } else {
    for (std::size_t i = 0; i < pool.size() && result == nullptr; i++) {
      if (slots[i].state == RequestState::Free) {
        result = &pool[i];
      }
    }
    if (result == nullptr) {
      result = &reject(Error::PoolExhausted, cmd);
    } else {
      Bytes frame;
      frame.push_back(kFrameMark);
      frame.push_back(static_cast<std::uint8_t>(params.size() + idBytes + 1));
      frame.push_back(static_cast<std::uint8_t>(cmd));
      if (idBytes >= 1) {
        frame.push_back(lowByte(id));
      }
      if (idBytes >= 2) {
        frame.push_back(highByte(id));
      }
      for (std::size_t i = 0; i < params.size(); i++) {
        frame.push_back(params[i]);
      }

      RequestSlot &s = *result->slot;
      s = RequestSlot{};
      s.cmd = cmd;
      s.id = matchId == kMatchFrameId ? id : matchId;
      s.idKind = idKind;
      s.sdoSlot = kNoSlot;
      s.state = RequestState::Pending;
      s.sentAtMs = clock.nowMs();
      pendingRequests++;

      Error sendError = Error::None;
      if (!port.write(DataView(frame))) {
        sendError = Error::SendFailed;
      } else if (options.cancelAfterSend && hasCancelFrame(static_cast<std::uint8_t>(cmd))) {
        // [особенность оригинала] кадр отмены сразу после команды; обязательность
        // для прошивки не проверена — отключается LinkOptions::cancelAfterSend.
        if (!sendCancelFrame(*result)) {
          sendError = Error::SendFailed;
        }
      }
      if (sendError != Error::None) {
        finish(*result, 0, sendError);
      }
    }
  }
  return *result;
}

void Link::finish(Request &r, std::uint8_t status, Error error) {
  if (r.slot != nullptr && r.slot->state == RequestState::Pending) {
    RequestSlot &s = *r.slot;
    s.status = status;
    s.error = error;
    s.state = RequestState::Done;
    pendingRequests--;
    if (s.completion != nullptr) {
      const Request::Completion call = s.completion;  // копия: колбэк может перезаписать себя
      void *ctx = s.completionCtx;
      call(r, ctx);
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

std::uint32_t Link::clockNow() {
  return clock.nowMs();
}

std::size_t Link::readRaw(std::uint8_t *dst, std::size_t cap) {
  std::size_t n = 0;
  if (port.isOpen()) {
    n = port.read(dst, cap);
  }
  return n;
}

void Link::sleepFor(milliseconds ms) {
  clock.sleepFor(ms);
}

std::size_t Link::portReads() {
  std::array<std::uint8_t, kPortReadBuf> buf{};
  std::size_t total = 0;
  bool reading = true;
  for (std::size_t i = 0; i < kMaxPortReads && reading; i++) {
    const std::size_t n = port.read(buf.data(), buf.size());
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
      const std::array<std::uint8_t, 3> keepAlive{kFrameMark, 1, kKeepAliveTag};
      static_cast<void>(port.write(DataView(keepAlive)));  // ответа не ожидается, результат не проверяется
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

// Link делает это сам, чтобы Request::data() для SDO/PDO/EMCY уже означало
// «данные объекта», а флаги «нет данных»/abort становились Error.
Error Link::specialize(Request &r, std::uint8_t base, DataView body) {
  Error result = Error::None;
  RequestSlot &s = *r.slot;
  s.data.clear();
  const bool isSdoRead = base == static_cast<std::uint8_t>(Cmd::SdoRead);
  const bool isSdoWrite = base == static_cast<std::uint8_t>(Cmd::SdoWrite);
  const bool hasNoDataFlag =
      base == static_cast<std::uint8_t>(Cmd::GetPdoLastData) || base == static_cast<std::uint8_t>(Cmd::ReadLastEmcy);
  if ((isSdoRead || isSdoWrite) && !body.empty()) {
    if ((body[0] & kAbortFlag) != 0) {
      // SDO abort: 4-байтный код после индекса и сабиндекса (короткое тело — код пуст)
      const std::size_t k = body.size() >= 8 ? 4 : body.size() >= kSdoBodyHeader ? body.size() - kSdoBodyHeader : 0;
      static_cast<void>(assignView(s.data, body.slice(kSdoBodyHeader, k)));
      result = Error::Aborted;
    } else if (isSdoRead && body.size() >= kSdoBodyHeader) {
      // отрезать [flag][idx_hi][idx_lo][sub]
      static_cast<void>(assignView(s.data, body.slice(kSdoBodyHeader, body.size() - kSdoBodyHeader)));
    }
    // тело ответа на запись не возвращается
  } else if (hasNoDataFlag && !body.empty()) {
    if (body[0] == kDevNoData) {
      result = Error::NoData;
    } else {
      static_cast<void>(assignView(s.data, body.slice(1, body.size() - 1)));  // [IsNew][данные] -> данные
    }
  } else {
    static_cast<void>(assignView(s.data, body));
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
          const std::array<std::uint8_t, 4> next{kFrameMark, 2, kSegNextTag, node};
          if (!port.write(DataView(next))) {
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
    const bool statusFrame = (payload[0] & kStatusFlag) != 0;
    const bool segmented = base == static_cast<std::uint8_t>(Cmd::SdoRead) && payload.size() > kSegMarkerOffset &&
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
      const Error error = specialize(*r, base, payload.slice(header, payload.size() - header));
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
