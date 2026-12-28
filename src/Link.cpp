//=========================================================================//
// КАНАЛ ЗАПРОС-ОТВЕТ (реализация)                                           //
//=========================================================================//
// Один poll() = один шаг обмена: чтение порта -> кадры -> запросы/события ->
// таймауты -> keep-alive. Порядок разбора кадра — onFrame; специфику
// отдельных классов (SDO-abort, флаг 0xFF «данных нет») см. specialize().

#include "cpm/Link.hpp"

#include <cstring>

#include "cpm/ByteOrder.hpp"

namespace cpm {

namespace {

constexpr uint8_t kFrameMark = 0x3A;
constexpr uint8_t kDevProcessing = 0x28;  // '(' — устройство выполняет команду
constexpr uint8_t kDevNoData = 0xFF;
constexpr uint8_t kKeepAliveTag = 0x40;
constexpr uint8_t kCancelTag = 0x60;
constexpr uint8_t kSegNextTag = 0x22;

// Максимальное число чтений порта за один poll (по 512 байт): без предела
// зацикленный ответ устройства не дал бы poll() вернуться.
constexpr int kMaxPortReads = 256;
constexpr size_t kPortReadBuf = 512;

// Заголовок сегментированного SDO-ответа: [0x10][node][x]['A'|0][ih][il][sub][total32]
constexpr uint16_t kSegHeaderLen = 11;

bool elapsed(uint32_t now, uint32_t t0, int32_t interval) {
  return static_cast<int32_t>(now - t0) >= interval;  // корректно при переполнении счётчика
}

}  // namespace

bool hasEvt(EvtMask mask, uint8_t bits) {
  return (bits & static_cast<uint8_t>(mask)) != 0;
}

//=========================================================================//
// Request                                                                  //
//=========================================================================//

void Request::setCompletion(Completion fn) {
  completion_ = std::move(fn);
  if (state_ != State::Pending && completion_) {
    Request::Completion call = completion_;
    call(*this);
  }
}

void Request::cancel() {
  if (state_ != State::Pending || link_ == nullptr)
    return;
  link_->sendCancelFrame(*this);
  link_->finish(*this, 0, Error::Cancelled);
}

void Request::release() {
  if (link_ == nullptr)
    return;  // «отклонённый» запрос — не в пуле
  if (state_ == State::Pending)
    cancel();
  completion_ = nullptr;
  data_.clear();
  data_.shrink_to_fit();
  total_ = 0;
  status_ = 0;
  error_ = Error::None;
  state_ = State::Free;
}

//=========================================================================//
// Link                                                                     //
//=========================================================================//

Link::Link(SerialPort &port, Clock &clock, size_t poolSize, LinkOptions options)
    : port_(port),
      clock_(clock),
      options_(options),
      reader_([this](uint16_t len, const uint8_t *payload) { onFrame(len, payload); }) {
  pool_.reserve(poolSize);
  for (size_t i = 0; i < poolSize; i++) {
    Request *r = new Request();
    r->link_ = this;
    pool_.emplace_back(r);
  }
}

Request &Link::reject(Error error, Cmd cmd) {
  rejected_.link_ = nullptr;
  rejected_.state_ = Request::State::Done;
  rejected_.error_ = error;
  rejected_.status_ = 0;
  rejected_.cmd_ = cmd;
  rejected_.data_.clear();
  return rejected_;
}

Request *Link::begin() {
  for (const auto &p : pool_) {
    if (p->state_ == Request::State::Free) {
      Request *r = p.get();
      r->cmd_ = static_cast<Cmd>(0);  // класс 0 не сопоставляется ни с каким кадром
      r->id_ = 0;
      r->idKind_ = IdKind::None;
      r->status_ = 0;
      r->error_ = Error::None;
      r->data_.clear();
      r->total_ = 0;
      r->manual_ = true;
      r->state_ = Request::State::Pending;
      r->sentAtMs_ = clock_.nowMs();
      pendingCount_++;
      return r;
    }
  }
  return nullptr;
}

void Link::complete(Request &r, Error error, uint8_t status) {
  if (r.manual_)
    finish(r, status, error);
}

bool Link::buildCancelFrame(Bytes &out, uint8_t cls, IdKind idKind, uint16_t id) {
  out.clear();
  if (!hasCancelFrame(cls))
    return false;  // 0x2B..0x2F, 0x3A, 0x3B..0x3F, 0x49 — у оригинала кадра отмены нет
  // Форма кадра отмены определяется классом, а не id команды: у COB-ID-классов
  // он всегда 4-байтный (DynamicPDO 0x33 идёт в кадре с node-id, отменяется по COB-ID).
  if (idKind == IdKind::Cob || isCobClass(cls)) {
    out = {kFrameMark, 4, kCancelTag, cls, static_cast<uint8_t>(id), static_cast<uint8_t>(id >> 8)};
    return true;
  }
  if (idKind == IdKind::Node || idKind == IdKind::None) {
    out = {kFrameMark, 3, kCancelTag, cls, static_cast<uint8_t>(id)};
    return true;
  }
  return false;
}

bool Link::sendCancelFrame(const Request &r) {
  Bytes frame;
  if (!buildCancelFrame(frame, static_cast<uint8_t>(r.cmd_), r.idKind_, r.id_))
    return false;
  return port_.write(frame.data(), frame.size());
}

bool Link::writeRaw(const uint8_t *data, size_t len) {
  return port_.isOpen() && port_.write(data, len);
}

bool Link::writeRaw(const Bytes &frame) {
  return writeRaw(frame.data(), frame.size());
}

Request &Link::send(Cmd cmd, IdKind idKind, uint16_t id, const Bytes &params, uint16_t matchId) {
  if (!port_.isOpen())
    return reject(Error::PortClosed, cmd);

  const size_t idBytes = static_cast<size_t>(idKind);
  if (1 + idBytes + params.size() > 255)
    return reject(Error::LimitExceeded, cmd);

  Request *r = nullptr;
  for (const auto &p : pool_) {
    if (p->state_ == Request::State::Free) {
      r = p.get();
      break;
    }
  }
  if (r == nullptr)
    return reject(Error::PoolExhausted, cmd);

  Bytes frame;
  frame.reserve(params.size() + 5);
  frame.push_back(kFrameMark);
  frame.push_back(static_cast<uint8_t>(1 + idBytes + params.size()));
  frame.push_back(static_cast<uint8_t>(cmd));
  if (idBytes >= 1)
    frame.push_back(static_cast<uint8_t>(id));
  if (idBytes >= 2)
    frame.push_back(static_cast<uint8_t>(id >> 8));
  frame.insert(frame.end(), params.begin(), params.end());

  r->cmd_ = cmd;
  r->id_ = matchId == kMatchFrameId ? id : matchId;
  r->idKind_ = idKind;
  r->status_ = 0;
  r->error_ = Error::None;
  r->data_.clear();
  r->total_ = 0;
  r->manual_ = false;
  r->state_ = Request::State::Pending;
  r->sentAtMs_ = clock_.nowMs();
  pendingCount_++;

  if (!port_.write(frame.data(), frame.size())) {
    finish(*r, 0, Error::SendFailed);
    return *r;
  }
  // [особенность оригинала] кадр отмены сразу после команды; обязательность
  // для прошивки не проверена — отключается LinkOptions::cancelAfterSend.
  if (options_.cancelAfterSend && hasCancelFrame(static_cast<uint8_t>(cmd))) {
    if (!sendCancelFrame(*r)) {
      finish(*r, 0, Error::SendFailed);
      return *r;
    }
  }
  return *r;
}

void Link::finish(Request &r, uint8_t status, Error error) {
  if (r.state_ != Request::State::Pending)
    return;
  r.status_ = status;
  r.error_ = error;
  r.state_ = Request::State::Done;
  pendingCount_--;
  if (r.completion_) {
    Request::Completion call = r.completion_;  // копия: колбэк может перезаписать себя
    call(r);
  }
}

void Link::abortAll(Error error) {
  for (const auto &p : pool_) {
    if (p->state_ == Request::State::Pending)
      finish(*p, 0, error);
  }
}

size_t Link::pendingCount() const {
  return pendingCount_;
}

void Link::setEventSink(EventSink sink) {
  eventSink_ = std::move(sink);
}

void Link::setKeepAliveEnabled(bool enabled) {
  keepAliveEnabled_ = enabled;
  lastKeepAliveMs_ = clock_.nowMs();
}

bool Link::keepAliveEnabled() const {
  return keepAliveEnabled_;
}

uint32_t Link::clockNow() {
  return clock_.nowMs();
}

size_t Link::readRaw(uint8_t *dst, size_t cap) {
  return port_.isOpen() ? port_.read(dst, cap) : 0;
}

void Link::sleepFor(milliseconds ms) {
  clock_.sleepFor(ms);
}

size_t Link::portReads() {
  uint8_t buf[kPortReadBuf];
  size_t total = 0;
  for (int i = 0; i < kMaxPortReads; i++) {
    const size_t n = port_.read(buf, sizeof(buf));
    if (n == 0)
      break;
    reader_.feed(buf, n);
    total += n;
  }
  return total;
}

size_t Link::poll() {
  if (polling_ || !port_.isOpen())
    return 0;
  polling_ = true;
  eventsDelivered_ = 0;

  portReads();
  checkTimeouts();

  if (keepAliveEnabled_ && options_.keepAlive) {
    const uint32_t now = clock_.nowMs();
    if (elapsed(now, lastKeepAliveMs_, static_cast<int32_t>(options_.keepAlivePeriod.count()))) {
      const uint8_t ka[3] = {kFrameMark, 1, kKeepAliveTag};
      port_.write(ka, 3);  // ответа не ожидается, результат не проверяется
      lastKeepAliveMs_ = now;
    }
  }

  polling_ = false;
  return eventsDelivered_;
}

void Link::checkTimeouts() {
  const uint32_t now = clock_.nowMs();
  for (const auto &p : pool_) {
    if (!p->manual_ && p->state_ == Request::State::Pending &&
        elapsed(now, p->sentAtMs_, static_cast<int32_t>(options_.timeout.count())))
      finish(*p, 0, Error::Timeout);
  }
}

// Класс-специфичный разбор тела ответа. Link делает это сам, чтобы
// Request::data() для SDO/PDO/EMCY уже означал «данные объекта», а флаги
// «нет данных»/abort становились Error.
void Link::specialize(Request &r, uint8_t base, const uint8_t *body, size_t n) {
  r.data_.assign(body, body + n);
  const bool isSdoRead = base == static_cast<uint8_t>(Cmd::SdoRead);
  const bool isSdoWrite = base == static_cast<uint8_t>(Cmd::SdoWrite);
  // Тело ответа SDO: [flag][idx_hi][idx_lo][sub][данные...] — как у оригинала,
  // где буфер записи начинался с payload+3 (см. protocol.md §5.1).
  if ((isSdoRead || isSdoWrite) && n >= 1) {
    if (body[0] & 0x80) {  // SDO abort: 4-байтный код после индекса и сабиндекса
      const size_t k = n >= 8 ? 4 : n - 4;
      r.data_.assign(body + 4, body + 4 + k);
      r.error_ = Error::Aborted;
      return;
    }
    if (isSdoRead && n >= 4)  // отрезать [flag][idx_hi][idx_lo][sub]
      r.data_.assign(body + 4, body + n);
    else
      r.data_.clear();
    return;
  }
  const bool hasNoDataFlag =
      base == static_cast<uint8_t>(Cmd::GetPdoLastData) || base == static_cast<uint8_t>(Cmd::ReadLastEmcy);
  if (hasNoDataFlag && n >= 1) {
    if (body[0] == kDevNoData) {
      r.data_.clear();
      r.error_ = Error::NoData;
      return;
    }
    r.data_.assign(body + 1, body + n);  // [IsNew][данные] -> данные
  }
}

void Link::onSegmentedSdo(Request &r, uint16_t len, const uint8_t *payload) {
  if (len < kSegHeaderLen) {
    finish(r, 0, Error::BadReply);
    return;
  }
  const uint8_t marker = payload[3];
  const uint8_t node = payload[1];
  const uint32_t total = getLe32(payload + 7);
  const uint8_t *data = payload + kSegHeaderLen;
  const size_t n = len - kSegHeaderLen;

  if (marker == 'A') {  // первый сегмент: начать накопление заново
    r.data_.clear();
    r.total_ = total;
    if (total > options_.maxSegmentedSize) {
      finish(r, 0, Error::LimitExceeded);
      return;
    }
  } else if (r.total_ == 0) {  // продолжение без начала
    finish(r, 0, Error::BadReply);
    return;
  }

  if (r.data_.size() + n > r.total_) {
    finish(r, 0, Error::BadReply);
    return;
  }
  r.data_.insert(r.data_.end(), data, data + n);

  if (r.data_.size() >= r.total_) {
    finish(r, 0, Error::None);
    return;
  }

  // запрос следующего сегмента: {':',2,0x22,node}
  const uint8_t next[4] = {kFrameMark, 2, kSegNextTag, node};
  if (!port_.write(next, sizeof(next)))
    finish(r, 0, Error::SendFailed);
}

void Link::handleEvent(uint16_t len, const uint8_t *payload) {
  if (len < 4 || !eventSink_)
    return;
  const uint8_t mask = payload[3];
  uint16_t off = 4;
  // Полей «нет данных» у событий не бывает: недособранный кадр обрезается.
  auto fits = [&](uint16_t n) { return static_cast<uint16_t>(len - off) >= n; };
  auto emit = [&](const Event &e) {
    eventSink_(e);
    eventsDelivered_++;
  };

  if (hasEvt(EvtMask::BootUp, mask)) {
    if (!fits(1))
      return;
    emit(BootUpEvent{NodeId{payload[off]}});
    off = static_cast<uint16_t>(off + 1);
  }
  if (hasEvt(EvtMask::Emcy, mask)) {
    if (!fits(9))
      return;
    EmcyEvent e;
    e.node = NodeId{payload[off]};
    for (size_t i = 0; i < e.data.size(); i++)
      e.data[i] = payload[off + 1 + i];
    emit(e);
    off = static_cast<uint16_t>(off + 9);
  }
  if (hasEvt(EvtMask::NmtError, mask)) {
    if (!fits(2))
      return;
    emit(NmtErrorEvent{NodeId{payload[off]}, payload[off + 1]});
    off = static_cast<uint16_t>(off + 2);
  }
  if (hasEvt(EvtMask::ReadSdo, mask)) {
    if (!fits(4))
      return;
    emit(SdoReadEvent{getLe16(payload + off + 1), payload[off + 3]});  // [pad][idx16][sub]
    off = static_cast<uint16_t>(off + 4);
  }
  if (hasEvt(EvtMask::WriteSdo, mask)) {
    if (!fits(1))
      return;
    const uint8_t l = payload[off];
    if (!fits(static_cast<uint16_t>(l + 1)))
      return;
    SdoWriteEvent e;
    if (l >= 4) {  // [x][idx16][sub][data...]
      e.index = getLe16(payload + off + 2);
      e.sub = payload[off + 4];
      e.data.assign(payload + off + 5, payload + off + 1 + l);
    }
    emit(e);
    off = static_cast<uint16_t>(off + 1 + l);
  }
  if (hasEvt(EvtMask::RemotePdo, mask)) {
    if (!fits(2))
      return;
    emit(RemotePdoEvent{CobId{getLe16(payload + off)}});
    off = static_cast<uint16_t>(off + 2);
  }
  if (hasEvt(EvtMask::RxPdo, mask)) {
    if (!fits(3))
      return;
    const uint8_t l = payload[off + 2];
    if (!fits(static_cast<uint16_t>(l + 3)))
      return;
    RxPdoEvent e;
    e.cobId = CobId{getLe16(payload + off)};
    e.data.assign(payload + off + 3, payload + off + 3 + l);
    emit(e);
  }
}

void Link::onFrame(uint16_t len, const uint8_t *payload) {
  if (len == 0)
    return;
  const uint8_t cls = payload[0];
  const uint8_t base = cls & 0x7F;
  if (base == 0)
    return;
  if (base == kEventClass) {
    handleEvent(len, payload);
    return;
  }

  // Сопоставление: точное совпадение id; иначе — единственный запрос класса.
  uint16_t frameId = 0;
  if (isCobClass(base) && len >= 3)
    frameId = getLe16(payload + 1);
  else if (len >= 2)
    frameId = payload[1];

  Request *byId = nullptr;
  Request *onlyOne = nullptr;
  size_t sameClass = 0;
  for (const auto &p : pool_) {
    if (p->state_ != Request::State::Pending || static_cast<uint8_t>(p->cmd_) != base)
      continue;
    sameClass++;
    if (p->id_ == frameId && byId == nullptr)
      byId = p.get();
    if (sameClass == 1)
      onlyOne = p.get();
  }
  Request *r = byId != nullptr ? byId : (sameClass == 1 ? onlyOne : nullptr);
  if (r == nullptr)
    return;  // ответ без запроса (поздний или чужой) — отбрасывается

  if (cls & 0x80) {  // кадр-статус: статус — последний байт
    const uint8_t st = payload[len - 1];
    if (st == kDevProcessing) {
      // '(' — устройство ещё выполняет; оригинал шлёт отмену и ждёт дальше
      if (options_.cancelOnProcessing)
        sendCancelFrame(*r);
      return;
    }
    finish(*r, st, Error::None);
    return;
  }

  if (base == static_cast<uint8_t>(Cmd::SdoRead) && len > 3 && (payload[3] == 'A' || payload[3] == 0x00)) {
    onSegmentedSdo(*r, len, payload);
    return;
  }

  const size_t hdr = isCobClass(base) ? 4 : 3;
  if (len < hdr) {
    finish(*r, 0, Error::BadReply);
    return;
  }
  specialize(*r, base, payload + hdr, len - hdr);
  finish(*r, 0, r->error_);
}

}  // namespace cpm
