//=========================================================================//
// ФАСАД (реализация): Master, Node, Pdo, SdoObject                         //
//=========================================================================//
// Почти каждый метод — собрать параметры по таблице команд (protocol.md §4)
// и вернуть Link::send(). Декодирование ответов — именованные функции-
// завершения (Completion): выходной параметр, переданный как ctx, заполняется,
// когда запрос завершился успешно.
//
// configureFromEds — небольшой автомат EdsJob: шаг = одна команда; переход к
// следующему — в poll(), когда подзапрос готов. Поток и «липкий» статус
// оригинального EDS_Load не нужны.

#include "cpm/Master.hpp"

#include <array>

#include "cpm/ByteOrder.hpp"
#include "cpm/Error.hpp"

namespace cpm {

namespace {

constexpr std::uint8_t kFrameMark = 0x3A;
constexpr std::uint8_t kAddModeManual = 2;
constexpr std::uint16_t kEdsMaxPdoCount = 0x200;
constexpr std::uint32_t kEdsMaxCobId = 0x7FF;
constexpr std::uint32_t kEdsMaxMapping = 8;
constexpr std::size_t kNameMax = 64;
constexpr std::uint8_t kDefaultTxType = 0xFF;
constexpr std::size_t kEmcyDataLen = 8;
constexpr std::size_t kNodeMaskBytes = 16;
constexpr std::int32_t kHandshakeTimeoutMs = 100;
constexpr std::int32_t kHandshakeSleepMs = 5;
constexpr std::size_t kHandshakeReplyLen = 10;
constexpr std::size_t kHandshakeBufLen = 256;

// Рукопожатие: "$00M\0" -> ответ, начинающийся с "!007565CPM".
constexpr std::array<std::uint8_t, 5> kHello{static_cast<std::uint8_t>('$'), static_cast<std::uint8_t>('0'),
                                             static_cast<std::uint8_t>('0'), static_cast<std::uint8_t>('M'), 0};
constexpr std::array<std::uint8_t, kHandshakeReplyLen> kExpected{
    static_cast<std::uint8_t>('!'), static_cast<std::uint8_t>('0'), static_cast<std::uint8_t>('0'),
    static_cast<std::uint8_t>('7'), static_cast<std::uint8_t>('5'), static_cast<std::uint8_t>('6'),
    static_cast<std::uint8_t>('5'), static_cast<std::uint8_t>('C'), static_cast<std::uint8_t>('P'),
    static_cast<std::uint8_t>('M')};
constexpr std::array<char, 16> kHexDigits{{'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'}};

using NodeList = FixedArray<NodeId, kMaxNodeIds>;
using PdoIdList = FixedArray<CobId, kMaxPdoIds>;

std::uint16_t toLe16Param(milliseconds ms) {
  return static_cast<std::uint16_t>(ms.count());
}

// "--- функция завершения: вызывается из poll() при готовности запроса -----"

void onNodeMask(Request &r, void *ctx) {
  // Битовая маска узлов (16 байт): бит i байта b = узел b*8+i+1.
  const DataView d = r.data();
  if (r.ok() && d.size() >= kNodeMaskBytes) {
    NodeList &out = *static_cast<NodeList *>(ctx);
    out.clear();
    for (std::size_t b = 0; b < kNodeMaskBytes; b++) {
      for (std::size_t i = 0; i < 8; i++) {
        if ((d[b] & (1u << i)) != 0) {
          out.push_back(NodeId{static_cast<std::uint8_t>(b * 8 + i + 1)});
        }
      }
    }
  }
}

void onFirmwareVersion(Request &r, void *ctx) {
  if (r.ok() && r.data().size() >= 2) {
    *static_cast<std::uint16_t *>(ctx) = getLe16(r.data(), 0);
  }
}

void onByte(Request &r, void *ctx) {
  if (r.ok() && !r.data().empty()) {
    *static_cast<std::uint8_t *>(ctx) = r.data()[0];
  }
}

void onPdoRead(Request &r, void *ctx) {
  // Ответ: [n][IsNew[n]][DLen[n]][данные...] — n = запрошенное число.
  PdoRead &io = *static_cast<PdoRead *>(ctx);
  const DataView d = r.data();
  const std::size_t n = io.cobIds.size();
  if (r.ok() && d.size() >= 1 + 2 * n) {
    io.results.clear();
    std::size_t off = 1 + 2 * n;
    bool complete = true;
    for (std::size_t i = 0; i < n && complete; i++) {
      const std::size_t len = d[1 + n + i];
      if (len > kPdoDataMax || off + len > d.size()) {
        complete = false;  // LEN кадра не согласован с телом
      } else {
        PdoData e;
        e.cobId = io.cobIds[i];
        e.isNew = d[1 + i];
        for (std::size_t j = 0; j < len; j++) {
          e.data.push_back(d[off + j]);
        }
        off += len;
        io.results.push_back(e);
      }
    }
  }
}

void onNmtState(Request &r, void *ctx) {
  if (r.ok() && !r.data().empty()) {
    *static_cast<NmtState *>(ctx) = static_cast<NmtState>(r.data()[0]);
  }
}

void onCobId(Request &r, void *ctx) {
  if (r.ok() && r.data().size() >= 2) {
    *static_cast<CobId *>(ctx) = CobId{getLe16(r.data(), 0)};
  }
}

void onLastEmcy(Request &r, void *ctx) {
  // Link уже снял флаг IsNew: data() — 8 байт EMCY; node заполнен при вызове.
  if (r.ok()) {
    EmcyEvent &out = *static_cast<EmcyEvent *>(ctx);
    const std::size_t n = r.data().size() < kEmcyDataLen ? r.data().size() : kEmcyDataLen;
    for (std::size_t i = 0; i < n; i++) {
      out.data[i] = r.data()[i];
    }
  }
}

void onPdoIds(Request &r, void *ctx) {
  const DataView d = r.data();
  if (r.ok()) {
    PdoIdList &out = *static_cast<PdoIdList *>(ctx);
    out.clear();
    const std::size_t count = d.size() / 2;
    for (std::size_t i = 0; i < count; i++) {
      out.push_back(CobId{getLe16(d, i * 2)});
    }
  }
}

void onBytes(Request &r, void *ctx) {
  if (r.ok()) {
    static_cast<void>(assignView(*static_cast<Bytes *>(ctx), r.data()));
  }
}

void onSdoRead(Request &r, void *ctx) {
  if (r.ok()) {
    static_cast<void>(assignView(*static_cast<SdoData *>(ctx), r.data()));
  }
}

void onPdoInfo(Request &r, void *ctx) {
  // Ответ: [LE16(PDONo)][RxTx][TxType][LE16(EventTimer)][EntryCnt][map × LE32]
  const DataView d = r.data();
  if (r.ok() && d.size() >= 7) {
    PdoMapping &out = *static_cast<PdoMapping *>(ctx);
    out.entries.clear();
    out.number = getLe16(d, 0);
    out.direction = static_cast<PdoDirection>(d[2]);
    out.txType = d[3];
    out.eventTimer = getLe16(d, 4);
    const std::size_t cnt = d[6];
    if (cnt <= kMaxPdoEntries && d.size() >= 7 + cnt * 4) {
      for (std::size_t i = 0; i < cnt; i++) {
        out.entries.push_back(getLe32(d, 7 + i * 4));
      }
    }
  }
}

// "--- EDS: доступ по строковым литералам и имена секций ---------------------"

bool edsValue(const EdsFile &eds, const char *section, const char *key, TextView &out) {
  return eds.value(viewOfCString(section, kNameMax), viewOfCString(key, kNameMax), out);
}

bool edsNumber(const EdsFile &eds, const char *section, const char *key, std::uint32_t &out) {
  return eds.number(viewOfCString(section, kNameMax), viewOfCString(key, kNameMax), out);
}

// Имя секции объекта словаря: "%04xsub%u" (например, "1400sub1").
void writeSectionName(std::array<char, 16> &name, std::uint16_t index, std::uint8_t sub) {
  std::size_t n = 0;
  for (std::int32_t shift = 12; shift >= 0; shift -= 4) {
    const std::size_t digit = static_cast<std::size_t>((index >> static_cast<std::uint32_t>(shift)) & 0xFu);
    name[n] = kHexDigits[digit];
    n++;
  }
  name[n] = 's';
  name[n + 1] = 'u';
  name[n + 2] = 'b';
  n += 3;
  const std::uint32_t value = sub;
  if (value >= 100) {
    name[n] = kHexDigits[value / 100];
    n++;
  }
  if (value >= 10) {
    name[n] = kHexDigits[(value / 10) % 10];
    n++;
  }
  name[n] = kHexDigits[value % 10];
}

bool sectionNumber(const EdsFile &eds, std::uint16_t index, std::uint8_t sub, std::uint32_t &out) {
  std::array<char, 16> name{};
  writeSectionName(name, index, sub);
  const std::size_t nameLen = 7 + (sub >= 100 ? 3 : (sub >= 10 ? 2 : 1));
  return eds.number(TextView(name.data(), nameLen), viewOfCString("DefaultValue", kNameMax), out);
}

// Кадр класса 0x30/0x31: {LE16(cobid)} + параметры.
Bytes makeFrame(std::uint8_t cmd, std::uint16_t cobId, DataView params) {
  Bytes f;
  f.push_back(kFrameMark);
  f.push_back(static_cast<std::uint8_t>(3 + params.size()));
  f.push_back(cmd);
  putLe16(f, cobId);
  for (std::size_t i = 0; i < params.size(); i++) {
    f.push_back(params[i]);
  }
  return f;
}

// Параметры кадра класса 0x30: {Offset, DLen, данные, tail}.
Bytes pdoWriteParams(DataView data, std::uint8_t offset, std::uint8_t tail) {
  Bytes p;
  p.push_back(offset);
  p.push_back(static_cast<std::uint8_t>(data.size()));
  for (std::size_t i = 0; i < data.size(); i++) {
    p.push_back(data[i]);
  }
  p.push_back(tail);
  return p;
}

Bytes cobParams(CobId cobId) {
  Bytes p;
  putLe16(p, cobId.value);
  return p;
}

}  // namespace

//=========================================================================//
// Дескрипторы                                                              //
//=========================================================================//

Node::Node(Master &owner, NodeId id) : master(owner), self(id) {
}
Pdo::Pdo(Master &owner, CobId id) : master(owner), cob(id) {
}
SdoObject::SdoObject(Master &owner, NodeId node, ObjectIndex idx) : master(owner), nodeId(node), obj(idx) {
}

//=========================================================================//
// Master                                                                   //
//=========================================================================//

Master::Master(Link &link) : channel(link) {
}

Request &Master::send(Cmd cmd, IdKind kind, std::uint16_t id, DataView params) {
  Request *result = nullptr;
  if (!isStarted) {
    result = &channel.reject(Error::NotStarted, cmd);
  } else {
    result = &channel.send(cmd, kind, id, params);
  }
  return *result;
}

Node Master::node(NodeId id) {
  return Node(*this, id);
}

Pdo Master::pdo(CobId id) {
  return Pdo(*this, id);
}

Request *Master::start(NodeId self, BaudRate baud) {
  lastError = Error::None;
  Request *result = nullptr;
  if (!self.valid()) {
    lastError = Error::InvalidArgument;
  } else if (!channel.writeRaw(DataView(kHello))) {
    lastError = Error::PortClosed;
  } else {
    std::array<std::uint8_t, kHandshakeReplyLen> reply{};
    std::size_t replyLen = 0;
    bool matched = false;
    const std::uint32_t deadline = channel.clockNow() + static_cast<std::uint32_t>(kHandshakeTimeoutMs);
    std::array<std::uint8_t, kHandshakeBufLen> buf{};
    bool waiting = true;
    while (waiting) {
      const std::size_t n = channel.readRaw(buf.data(), buf.size());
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
      } else if (static_cast<std::int32_t>(channel.clockNow() - deadline) >= 0) {
        waiting = false;
      }
      if (waiting) {
        channel.sleepFor(milliseconds{kHandshakeSleepMs});
      }
    }
    if (!matched) {
      lastError = Error::HandshakeFailed;
    } else {
      Bytes params;
      params.push_back(static_cast<std::uint8_t>(baud));
      Request &r = channel.send(Cmd::InitMaster, IdKind::Node, self.value, DataView(params));
      result = &r;
      if (r.ready()) {  // ошибка записи и т.п.
        lastError = r.error();
      } else {
        selfId = self;
        startRequest = &r;
      }
    }
  }
  return result;
}

void Master::shutdown() {
  const std::array<std::uint8_t, 3> frame{kFrameMark, 1, static_cast<std::uint8_t>(Cmd::Shutdown)};
  channel.setKeepAliveEnabled(false);
  channel.abortAll(Error::Cancelled);
  static_cast<void>(channel.writeRaw(DataView(frame)));
  edsJobRunning = false;
  startRequest = nullptr;
  isStarted = false;
}

Request &Master::addNode(NodeId id, milliseconds delay, milliseconds responseTimeout) {
  Bytes p;
  p.push_back(kAddModeManual);
  putLe16(p, toLe16Param(delay));
  putLe16(p, toLe16Param(responseTimeout));
  return send(Cmd::AddNode, IdKind::Node, id.value, DataView(p));
}

Request &Master::removeNode(NodeId id) {
  return send(Cmd::RemoveNode, IdKind::Node, id.value);
}

Request &Master::removeAndResetNode(NodeId id) {
  return send(Cmd::RemoveAndResetNode, IdKind::Node, id.value);
}

Request &Master::scan(NodeList &out) {
  Bytes p;  // весь диапазон 1..127
  p.push_back(0);
  p.push_back(0);
  Request &r = send(Cmd::ScanNode, IdKind::None, 0, DataView(p));
  r.setCompletion(&onNodeMask, &out);
  return r;
}

Request &Master::nodeList(NodeList &out) {
  Request &r = send(Cmd::GetNodeList, IdKind::None, 0);
  r.setCompletion(&onNodeMask, &out);
  return r;
}

Request &Master::firmwareVersion(std::uint16_t &out) {
  Request &r = send(Cmd::GetFirmwareVersion, IdKind::None, 0);
  r.setCompletion(&onFirmwareVersion, &out);
  return r;
}

Request &Master::setListenOnly(bool enable) {
  Bytes p;
  p.push_back(static_cast<std::uint8_t>(enable ? 1 : 0));
  return send(Cmd::SetMasterMode, IdKind::None, 0, DataView(p));
}

Request &Master::masterMode(std::uint8_t &out) {
  Request &r = send(Cmd::GetMasterMode, IdKind::None, 0);
  r.setCompletion(&onByte, &out);
  return r;
}

Request &Master::canStatus(std::uint8_t &out) {
  Request &r = send(Cmd::GetCanStatus, IdKind::Node, 0);
  r.setCompletion(&onByte, &out);
  return r;
}

Request &Master::sendSync(CobId cobId, milliseconds period, std::uint32_t times) {
  Bytes p;
  putLe16(p, toLe16Param(period));
  putLe32(p, times);
  return send(Cmd::SendSyncMsg, IdKind::Cob, cobId.value, DataView(p));
}

Request &Master::setPdoRemotePolling(const FixedArray<CobId, kMaxPdosPerPolling> &cobIds, milliseconds period) {
  Request *result = nullptr;
  const std::size_t n = cobIds.size();
  if (n == 0 || n > kMaxPdosPerPolling) {
    result = &channel.reject(Error::InvalidArgument, Cmd::SetPdoRemotePolling);
  } else {
    Bytes p;
    p.push_back(static_cast<std::uint8_t>(n));
    for (std::size_t i = 0; i < n; i++) {
      putLe16(p, cobIds[i].value);
    }
    putLe16(p, toLe16Param(period));
    result = &send(Cmd::SetPdoRemotePolling, IdKind::None, 0, DataView(p));
  }
  return *result;
}

Request &Master::readPdos(PdoRead &io) {
  Request *result = nullptr;
  const std::size_t n = io.cobIds.size();
  if (n == 0 || n > kMaxPdosPerRead) {
    result = &channel.reject(Error::InvalidArgument, Cmd::GetMultiPdoData);
  } else {
    // (PDOCnt > 25 отсекается здесь, LEN кадра всегда согласован с телом)
    Bytes p;
    p.push_back(static_cast<std::uint8_t>(n));
    for (std::size_t i = 0; i < n; i++) {
      putLe16(p, io.cobIds[i].value);
    }
    io.results.clear();
    result = &send(Cmd::GetMultiPdoData, IdKind::None, 0, DataView(p));
    result->setCompletion(&onPdoRead, &io);
  }
  return *result;
}

void Master::setEventSink(EventSink sink, void *ctx) {
  channel.setEventSink(sink, ctx);
}

std::size_t Master::poll() {
  const std::size_t events = channel.poll();

  if (startRequest != nullptr && startRequest->ready()) {
    if (startRequest->ok()) {
      isStarted = true;
      channel.setKeepAliveEnabled(true);
    } else {
      lastError = startRequest->error();
      selfId = NodeId{0};
    }
    startRequest = nullptr;
  }
  stepEdsJob();
  return events;
}

//=========================================================================//
// EDS: настройка узла                                                      //
//=========================================================================//

// Один PDO из EDS: связь — [base] sub1 (COB-ID), sub2 (тип передачи),
// sub5 (event timer, TPDO); mapping — [base+0x200]. end = список закончился
// (секции sub1 нет). has = PDO ставится (COB-ID в 11 битах).
void Master::edsPdo(const EdsFile &eds, std::uint16_t base, PdoDirection dir, PdoMapping &m, bool &end, bool &has) {
  end = false;
  has = false;
  m = PdoMapping{};
  m.direction = dir;

  std::uint32_t cobId = 0;
  if (!sectionNumber(eds, base, 1, cobId)) {
    end = true;
  } else if (cobId >= 1 && cobId <= kEdsMaxCobId) {
    m.cobId = CobId{static_cast<std::uint16_t>(cobId)};

    std::uint32_t txType = 0;
    m.txType = sectionNumber(eds, base, 2, txType) ? static_cast<std::uint8_t>(txType) : kDefaultTxType;
    if (dir == PdoDirection::Tx) {
      std::uint32_t timer = 0;
      m.eventTimer = sectionNumber(eds, base, 5, timer) ? static_cast<std::uint16_t>(timer) : 0;
    }

    const std::uint16_t mapBase = static_cast<std::uint16_t>(base + 0x200u);
    std::uint32_t count = 0;
    if (sectionNumber(eds, mapBase, 0, count) && count >= 1 && count <= kEdsMaxMapping) {
      for (std::uint32_t j = 1; j <= count; j++) {
        std::uint32_t v = 0;
        if (!sectionNumber(eds, mapBase, static_cast<std::uint8_t>(j), v)) {
          break;  // запись не разобралась — PDO ставится с тем, что есть
        }
        m.entries.push_back(v);
      }
    }
    has = true;
  }
  // иначе PDO выключен (cobId == 0) или COB-ID вне 11 бит — пропускается
}

Request &Master::installPdoFrame(NodeId node, const PdoMapping &m) {
  Bytes p;
  putLe16(p, m.cobId.value);
  p.push_back(static_cast<std::uint8_t>(m.direction));
  putLe16(p, m.number);
  p.push_back(m.txType);
  putLe16(p, m.eventTimer);
  p.push_back(static_cast<std::uint8_t>(m.entries.size()));
  for (std::size_t i = 0; i < m.entries.size(); i++) {
    putLe32(p, m.entries[i]);
  }
  return channel.send(Cmd::InstallPdoList, IdKind::Node, node.value, DataView(p));
}

Request *Master::configureFromEds(NodeId id, const EdsFile &eds, milliseconds delay, milliseconds responseTimeout) {
  lastError = Error::None;
  Request *result = nullptr;
  if (!eds.valid() || !id.valid()) {
    lastError = Error::InvalidArgument;
  } else if (!isStarted) {
    lastError = Error::NotStarted;
  } else if (edsJobRunning) {
    lastError = Error::Busy;
  } else {
    result = channel.begin();
    if (result == nullptr) {
      lastError = Error::PoolExhausted;
    } else {
      edsJob = EdsJob{};
      edsJob.handle = result;
      edsJob.eds = &eds;
      edsJob.node = id;
      edsJob.delay = delay;
      edsJob.responseTimeout = responseTimeout;
      edsJobRunning = true;
    }
  }
  return result;
}

void Master::finishEds(EdsJob &job, Error error, std::uint8_t status) {
  // Снять активность до complete(): колбэк пользователя может запустить новую цепочку.
  edsJobRunning = false;
  channel.complete(*job.handle, error, status);
}

// PDO из EDS для направления dir: RPDO — [1400+i], TPDO — [1800+i].
void Master::pdoEdsStep(EdsJob &job, PdoDirection dir, EdsStep &step) {
  const std::uint16_t i = job.pdoIndex;
  const std::uint16_t base = static_cast<std::uint16_t>((dir == PdoDirection::Rx ? 0x1400u : 0x1800u) + i);
  PdoMapping m;
  bool end = false;
  bool has = false;
  edsPdo(*job.eds, base, dir, m, end, has);
  if (end || i + 1u >= kEdsMaxPdoCount) {  // список закончился — к следующему
    job.step = dir == PdoDirection::Rx ? EdsStepNo::Tpdo : EdsStepNo::Done;
    job.pdoIndex = 0;
  } else {
    job.pdoIndex = static_cast<std::uint16_t>(i + 1u);
  }
  if (has) {
    m.number = static_cast<std::uint16_t>(i + 1u);
    step.request = &installPdoFrame(job.node, m);
  }
}

void Master::nextEdsStep(EdsJob &job, EdsStep &step) {
  step.request = nullptr;
  step.finished = false;
  switch (job.step) {
    case EdsStepNo::AddNode:
      step.request = &addNode(job.node, job.delay, job.responseTimeout);
      job.step = EdsStepNo::NmtStart;
      break;

    case EdsStepNo::NmtStart: {
      // Секция [1000] обязательна: её нет — файл не EDS устройства.
      TextView deviceType;
      if (!edsValue(*job.eds, "1000", "DefaultValue", deviceType)) {
        finishEds(job, Error::InvalidArgument, 0);
        step.finished = true;
      } else {
        step.request = &node(job.node).nmt(NmtCommand::Start);
        job.step = EdsStepNo::Sync;
      }
      break;
    }

    case EdsStepNo::Sync: {  // [1005] SYNC COB-ID -> список мастера; секция необязательна
      job.step = EdsStepNo::Emcy;
      TextView text;
      if (edsValue(*job.eds, "1005", "DefaultValue", text)) {
        std::uint32_t v = 0;
        if (!edsNumber(*job.eds, "1005", "DefaultValue", v)) {
          finishEds(job, Error::InvalidArgument, 0);
          step.finished = true;
        } else {
          step.request = &node(job.node).listSyncId(CobId{static_cast<std::uint16_t>(v)});
        }
      }
      break;
    }

    case EdsStepNo::Emcy: {  // [1014] EMCY COB-ID -> список мастера; 0 или > 0x7FF — пропустить
      job.step = EdsStepNo::Rpdo;
      TextView text;
      if (edsValue(*job.eds, "1014", "DefaultValue", text)) {
        std::uint32_t v = 0;
        if (!edsNumber(*job.eds, "1014", "DefaultValue", v)) {
          finishEds(job, Error::InvalidArgument, 0);
          step.finished = true;
        } else if (v >= 1 && v <= kEdsMaxCobId) {
          step.request = &node(job.node).listEmcyId(CobId{static_cast<std::uint16_t>(v)});
        }
      }
      break;
    }

    case EdsStepNo::Rpdo:  // RPDO: [1400+i], mapping [1600+i]
      pdoEdsStep(job, PdoDirection::Rx, step);
      break;

    case EdsStepNo::Tpdo:  // TPDO: [1800+i], mapping [1A00+i]
      pdoEdsStep(job, PdoDirection::Tx, step);
      break;

    default:
      finishEds(job, Error::None, 0);
      step.finished = true;
      break;
  }
}

void Master::stepEdsJob() {
  if (edsJobRunning) {
    bool running = true;
    while (running && edsJobRunning) {
      EdsJob &job = edsJob;

      // Оценить завершённый подзапрос.
      if (job.sub != nullptr) {
        if (!job.sub->ready()) {
          running = false;  // ждём ответ устройства
        } else {
          const bool ok = job.sub->ok();
          const Error err = job.sub->error();
          const std::uint8_t st = job.sub->status();
          job.sub->release();
          job.sub = nullptr;
          if (!ok) {
            finishEds(job, err, st);
            running = false;
          }
        }
      }

      // Выполнить шаги, пока один из них не отправит команду.
      if (running && edsJobRunning) {
        EdsStep step;
        nextEdsStep(job, step);
        if (step.finished) {
          running = false;  // цепочка завершена
        } else if (step.request != nullptr) {
          job.sub = step.request;
        }
      }
    }
  }
}

//=========================================================================//
// Node                                                                     //
//=========================================================================//

Request &Node::nmt(NmtCommand command) {
  Bytes p;
  p.push_back(static_cast<std::uint8_t>(command));
  return master.send(Cmd::NmtChangeState, IdKind::Node, self.value, DataView(p));
}

Request &Node::nmtState(NmtState &out) {
  Request &r = master.send(Cmd::NmtGetState, IdKind::Node, self.value);
  r.setCompletion(&onNmtState, &out);
  return r;
}

Request &Node::startHeartbeat(milliseconds produceTime, milliseconds consumeTime) {
  Bytes p;
  putLe16(p, toLe16Param(produceTime));
  putLe16(p, toLe16Param(consumeTime));
  return master.send(Cmd::NmtHeartbeat, IdKind::Node, self.value, DataView(p));
}

Request &Node::startGuarding(milliseconds guardTime, std::uint8_t lifeTime) {
  Bytes p;
  putLe16(p, toLe16Param(guardTime));
  p.push_back(lifeTime);
  return master.send(Cmd::NmtGuarding, IdKind::Node, self.value, DataView(p));
}

SdoObject Node::sdo(std::uint16_t index, std::uint8_t sub) const {
  return SdoObject(master, self, ObjectIndex{index, sub});
}

Request &Node::setResponseTiming(milliseconds delay, milliseconds responseTimeout) {
  Bytes p;
  putLe16(p, toLe16Param(delay));
  putLe16(p, toLe16Param(responseTimeout));
  return master.send(Cmd::DelayAndResponseTimeout, IdKind::Node, self.value, DataView(p));
}

Request &Node::listSyncId(CobId cobId) {
  return master.send(Cmd::SetSyncList, IdKind::Node, self.value, DataView(cobParams(cobId)));
}

Request &Node::setSyncId(CobId cobId) {
  return master.send(Cmd::ChangeSyncId, IdKind::Node, self.value, DataView(cobParams(cobId)));
}

Request &Node::syncId(CobId &out) {
  Request &r = master.send(Cmd::GetSyncId, IdKind::Node, self.value);
  r.setCompletion(&onCobId, &out);
  return r;
}

Request &Node::listEmcyId(CobId cobId) {
  return master.send(Cmd::SetEmcyList, IdKind::Node, self.value, DataView(cobParams(cobId)));
}

Request &Node::setEmcyId(CobId cobId) {
  return master.send(Cmd::ChangeEmcyId, IdKind::Node, self.value, DataView(cobParams(cobId)));
}

Request &Node::emcyId(CobId &out) {
  Request &r = master.send(Cmd::GetEmcyId, IdKind::Node, self.value);
  r.setCompletion(&onCobId, &out);
  return r;
}

Request &Node::lastEmcy(EmcyEvent &out) {
  out.node = self;
  Request &r = master.send(Cmd::ReadLastEmcy, IdKind::Node, self.value);
  r.setCompletion(&onLastEmcy, &out);
  return r;
}

Request &Node::pdoIds(PdoDirection direction, PdoIdList &out) {
  const Cmd cmd = direction == PdoDirection::Rx ? Cmd::GetRxPdoId : Cmd::GetTxPdoId;
  Request &r = master.send(cmd, IdKind::Node, self.value);
  r.setCompletion(&onPdoIds, &out);
  return r;
}

Request &Node::installPdo(const PdoMapping &mapping) {
  Request *result = nullptr;
  if (mapping.entries.size() > kMaxPdoEntries) {
    result = &master.link().reject(Error::LimitExceeded, Cmd::InstallPdoList);
  } else {
    result = &master.installPdoFrame(self, mapping);
  }
  return *result;
}

Request &Node::removePdo(CobId cobId, std::uint8_t entry) {
  Bytes p = cobParams(cobId);
  p.push_back(entry);
  return master.send(Cmd::RemovePdoList, IdKind::Node, self.value, DataView(p));
}

Request &Node::definePdoEntry(CobId cobId, PdoDirection dir, std::uint8_t entry, std::uint32_t value) {
  // В кадр идёт node-id, запись ожидания и отмена — по COB-ID.
  Bytes p = cobParams(cobId);
  p.push_back(static_cast<std::uint8_t>(dir));
  p.push_back(entry);
  putLe32(p, value);
  return master.link().send(Cmd::DynamicPdo, IdKind::Node, self.value, DataView(p), cobId.value);
}

//=========================================================================//
// SdoObject                                                               //
//=========================================================================//

Request &SdoObject::read(SdoData &out) {
  Bytes p;
  putLe16(p, obj.index);
  p.push_back(obj.sub);
  // Link уже отрезал заголовок [flag][idx][sub]; abort -> Error::Aborted.
  Request &r = master.send(Cmd::SdoRead, IdKind::Node, nodeId.value, DataView(p));
  r.setCompletion(&onSdoRead, &out);
  return r;
}

Request &SdoObject::write(DataView data) {
  Request *result = nullptr;
  if (data.size() > kMaxSdoWrite) {
    result = &master.link().reject(Error::LimitExceeded, Cmd::SdoWrite);
  } else {
    Bytes p;
    putLe16(p, obj.index);
    p.push_back(obj.sub);
    putLe16(p, static_cast<std::uint16_t>(data.size()));
    for (std::size_t i = 0; i < data.size(); i++) {
      p.push_back(data[i]);
    }
    result = &master.send(Cmd::SdoWrite, IdKind::Node, nodeId.value, DataView(p));
  }
  return *result;
}

Request &SdoObject::abort(std::uint32_t code) {
  Bytes p;
  putLe16(p, obj.index);
  p.push_back(obj.sub);
  putLe32(p, code);
  return master.send(Cmd::SdoAbort, IdKind::Node, nodeId.value, DataView(p));
}

//=========================================================================//
// Pdo                                                                      //
//=========================================================================//

Request &Pdo::readLast(Bytes &out) {
  Request &r = master.send(Cmd::GetPdoLastData, IdKind::Cob, cob.value);
  r.setCompletion(&onBytes, &out);
  return r;
}

Request &Pdo::write(DataView data, std::uint8_t offset) {
  return master.send(Cmd::PdoWrite, IdKind::Cob, cob.value, DataView(pdoWriteParams(data, offset, 0x00)));
}

bool Pdo::writeFast(DataView data, std::uint8_t offset) {
  return master.link().writeRaw(DataView(
      makeFrame(static_cast<std::uint8_t>(Cmd::PdoWrite), cob.value, DataView(pdoWriteParams(data, offset, 0x01)))));
}

Request &Pdo::remote(Bytes &out) {
  Bytes p;
  p.push_back(0x00);
  Request &r = master.send(Cmd::PdoRemote, IdKind::Cob, cob.value, DataView(p));
  r.setCompletion(&onBytes, &out);
  return r;
}

bool Pdo::remoteFast() {
  Bytes p;
  p.push_back(0x01);
  return master.link().writeRaw(DataView(makeFrame(static_cast<std::uint8_t>(Cmd::PdoRemote), cob.value, DataView(p))));
}

Request &Pdo::setTxType(std::uint8_t txType) {
  Bytes p;
  p.push_back(txType);
  return master.send(Cmd::PdoTxType, IdKind::Cob, cob.value, DataView(p));
}

Request &Pdo::setEventTimer(milliseconds timer) {
  Bytes p;
  putLe16(p, toLe16Param(timer));
  return master.send(Cmd::PdoEventTimer, IdKind::Cob, cob.value, DataView(p));
}

Request &Pdo::setInhibitTime(milliseconds time) {
  Bytes p;
  putLe16(p, toLe16Param(time));
  return master.send(Cmd::PdoInhibitTime, IdKind::Cob, cob.value, DataView(p));
}

Request &Pdo::setUsedEntries(std::uint8_t entry) {
  Bytes p;
  p.push_back(entry);
  return master.send(Cmd::PdoUseEntry, IdKind::Cob, cob.value, DataView(p));
}

Request &Pdo::changeId(CobId newId) {
  Bytes p;
  putLe16(p, cob.value);
  putLe16(p, newId.value);
  // Кадр без id-байта; запись и отмена — по новому COB-ID (класс 0x32 COB-ID-овый).
  return master.link().send(Cmd::ChangePdoId, IdKind::None, newId.value, DataView(p));
}

Request &Pdo::info(PdoMapping &out) {
  out.cobId = cob;
  Request &r = master.send(Cmd::GetPdoMapInfo, IdKind::Cob, cob.value);
  r.setCompletion(&onPdoInfo, &out);
  return r;
}

}  // namespace cpm
