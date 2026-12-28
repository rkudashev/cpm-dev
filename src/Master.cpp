//=========================================================================//
// ФАСАД (реализация): Master, Node, Pdo, SdoObject                         //
//=========================================================================//
// Почти каждый метод — собрать параметры по таблице команд (protocol.md §4)
// и вернуть Link::send(). Декодирование ответов — лямбды в setCompletion:
// out-параметр заполняется, когда запрос завершился успешно.
//
// configureFromEds — небольшой автомат EdsJob: шаг = одна команда; переход к
// следующему — в poll(), когда подзапрос готов. Поток и «липкий» статус
// оригинального EDS_Load не нужны.

#include "cpm/Master.hpp"

#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>

#include "cpm/ByteOrder.hpp"
#include "cpm/Error.hpp"

namespace cpm {

namespace {

constexpr uint8_t kFrameMark = 0x3A;
constexpr uint8_t kAddModeManual = 2;
constexpr size_t kMaxPdosPerRead = 25;
constexpr size_t kMaxPdosPerPolling = 125;
constexpr size_t kMaxSdoWrite = 248;  // LEN = 1 + 1 + 5 + n <= 255
constexpr uint16_t kEdsMaxPdoCount = 0x200;
constexpr uint32_t kEdsMaxCobId = 0x7FF;

using Out = std::function<void(Request &)>;

// Вызвать f при успешном завершении запроса.
Request &onOk(Request &r, Out f) {
  r.setCompletion([f](Request &q) {
    if (q.ok())
      f(q);
  });
  return r;
}

// Битовая маска узлов (16 байт): бит i байта b = узел b*8+i+1.
bool decodeNodeMask(const Bytes &d, std::vector<NodeId> &out) {
  if (d.size() < 16)
    return false;
  out.clear();
  for (size_t b = 0; b < 16; b++) {
    for (size_t i = 0; i < 8; i++) {
      if (d[b] & (1u << i))
        out.push_back(NodeId{static_cast<uint8_t>(b * 8 + i + 1)});
    }
  }
  return true;
}

}  // namespace

//=========================================================================//
// Дескрипторы                                                              //
//=========================================================================//

Node::Node(Master &master, NodeId id) : master_(master), id_(id) {
}
Pdo::Pdo(Master &master, CobId cobId) : master_(master), cobId_(cobId) {
}
SdoObject::SdoObject(Master &master, NodeId node, ObjectIndex index) : master_(master), node_(node), index_(index) {
}

//=========================================================================//
// Master                                                                   //
//=========================================================================//

struct Master::EdsJob {
  Request *handle = nullptr;  // запрос, возвращённый configureFromEds
  Request *sub = nullptr;     // текущая команда цепочки
  const EdsFile *eds = nullptr;
  NodeId node;
  milliseconds delay{0};
  milliseconds responseTimeout{0};
  int step = 0;
  uint16_t pdoIndex = 0;  // i в [1400+i] / [1800+i]
};

Master::Master(Link &link) : link_(link) {
}

Master::~Master() = default;

Request &Master::send(Cmd cmd, IdKind kind, uint16_t id, const Bytes &params) {
  if (!started_)
    return link_.reject(Error::NotStarted, cmd);
  return link_.send(cmd, kind, id, params);
}

Node Master::node(NodeId id) {
  return Node(*this, id);
}

Pdo Master::pdo(CobId id) {
  return Pdo(*this, id);
}

Request *Master::start(NodeId self, BaudRate baud) {
  error_ = Error::None;
  if (!self.valid()) {
    error_ = Error::InvalidArgument;
    return nullptr;
  }

  // Рукопожатие: "$00M\0" -> ответ, начинающийся с "!007565CPM".
  static const char kHello[5] = {'$', '0', '0', 'M', '\0'};
  static const char kExpected[10] = {'!', '0', '0', '7', '5', '6', '5', 'C', 'P', 'M'};
  if (!link_.writeRaw(reinterpret_cast<const uint8_t *>(kHello), sizeof(kHello))) {
    error_ = Error::PortClosed;
    return nullptr;
  }
  Bytes reply;
  const uint32_t deadline = link_.clockNow() + 100;
  while (true) {
    uint8_t buf[256];
    const size_t n = link_.readRaw(buf, sizeof(buf));
    if (n > 0) {
      reply.insert(reply.end(), buf, buf + n);
      if (reply.size() >= sizeof(kExpected) && std::memcmp(reply.data(), kExpected, sizeof(kExpected)) == 0)
        break;
      if (reply.size() > sizeof(kExpected)) {  // пришло что-то другое
        error_ = Error::HandshakeFailed;
        return nullptr;
      }
    }
    if (static_cast<int32_t>(link_.clockNow() - deadline) >= 0) {
      error_ = Error::HandshakeFailed;
      return nullptr;
    }
    link_.sleepFor(milliseconds{5});
  }

  Bytes params{static_cast<uint8_t>(baud)};
  Request &r = link_.send(Cmd::InitMaster, IdKind::Node, self.value, params);
  if (r.ready()) {  // ошибка записи и т.п.
    error_ = r.error();
    return &r;
  }
  nodeId_ = self;
  startRequest_ = &r;
  return &r;
}

void Master::shutdown() {
  const uint8_t frame[3] = {kFrameMark, 1, static_cast<uint8_t>(Cmd::Shutdown)};
  link_.setKeepAliveEnabled(false);
  link_.abortAll(Error::Cancelled);
  link_.writeRaw(frame, sizeof(frame));
  edsJob_.reset();
  startRequest_ = nullptr;
  started_ = false;
}

Request &Master::addNode(NodeId id, milliseconds delay, milliseconds responseTimeout) {
  Bytes p;
  p.push_back(kAddModeManual);
  putLe16(p, static_cast<uint16_t>(delay.count()));
  putLe16(p, static_cast<uint16_t>(responseTimeout.count()));
  return send(Cmd::AddNode, IdKind::Node, id.value, p);
}

Request &Master::removeNode(NodeId id) {
  return send(Cmd::RemoveNode, IdKind::Node, id.value);
}

Request &Master::removeAndResetNode(NodeId id) {
  return send(Cmd::RemoveAndResetNode, IdKind::Node, id.value);
}

Request &Master::scan(std::vector<NodeId> &out) {
  Bytes p{0, 0};  // весь диапазон 1..127
  return onOk(send(Cmd::ScanNode, IdKind::None, 0, p), [&out](Request &r) { decodeNodeMask(r.data(), out); });
}

Request &Master::nodeList(std::vector<NodeId> &out) {
  return onOk(send(Cmd::GetNodeList, IdKind::None, 0), [&out](Request &r) { decodeNodeMask(r.data(), out); });
}

Request &Master::firmwareVersion(uint16_t &out) {
  return onOk(send(Cmd::GetFirmwareVersion, IdKind::None, 0), [&out](Request &r) {
    if (r.data().size() >= 2)
      out = getLe16(r.data().data());
  });
}

Request &Master::setListenOnly(bool enable) {
  return send(Cmd::SetMasterMode, IdKind::None, 0, Bytes{static_cast<uint8_t>(enable ? 1 : 0)});
}

Request &Master::masterMode(uint8_t &out) {
  return onOk(send(Cmd::GetMasterMode, IdKind::None, 0), [&out](Request &r) {
    if (!r.data().empty())
      out = r.data()[0];
  });
}

Request &Master::canStatus(uint8_t &out) {
  return onOk(send(Cmd::GetCanStatus, IdKind::Node, 0), [&out](Request &r) {
    if (!r.data().empty())
      out = r.data()[0];
  });
}

Request &Master::sendSync(CobId cobId, milliseconds period, uint32_t times) {
  Bytes p;
  putLe16(p, period.count());
  putLe32(p, times);
  return send(Cmd::SendSyncMsg, IdKind::Cob, cobId.value, p);
}

Request &Master::setPdoRemotePolling(const std::vector<CobId> &cobIds, milliseconds period) {
  if (cobIds.empty() || cobIds.size() > kMaxPdosPerPolling)
    return link_.reject(Error::InvalidArgument, Cmd::SetPdoRemotePolling);
  Bytes p{static_cast<uint8_t>(cobIds.size())};
  for (const CobId c : cobIds)
    putLe16(p, c.value);
  putLe16(p, static_cast<uint16_t>(period.count()));
  return send(Cmd::SetPdoRemotePolling, IdKind::None, 0, p);
}

Request &Master::readPdos(const std::vector<CobId> &cobIds, std::vector<PdoData> &out) {
  if (cobIds.empty() || cobIds.size() > kMaxPdosPerRead)
    return link_.reject(Error::InvalidArgument, Cmd::GetMultiPdoData);
  Bytes p{static_cast<uint8_t>(cobIds.size())};
  for (const CobId c : cobIds)
    putLe16(p, c.value);
  // Ответ: [n][IsNew[n]][DLen[n]][данные...] — n = запрошенное число
  // (PDOCnt > 25 отсекается здесь, LEN кадра всегда согласован с телом).
  const size_t n = cobIds.size();
  return onOk(send(Cmd::GetMultiPdoData, IdKind::None, 0, p), [&out, cobIds, n](Request &r) {
    const Bytes &d = r.data();
    if (d.size() < 1 + 2 * n)
      return;
    out.clear();
    size_t off = 1 + 2 * n;
    for (size_t i = 0; i < n; i++) {
      PdoData e;
      e.cobId = cobIds[i];
      e.isNew = d[1 + i];
      const uint8_t len = d[1 + n + i];
      if (off + len > d.size())
        return;
      e.data.assign(d.begin() + static_cast<std::ptrdiff_t>(off), d.begin() + static_cast<std::ptrdiff_t>(off + len));
      off += len;
      out.push_back(e);
    }
  });
}

void Master::setEventSink(EventSink sink) {
  link_.setEventSink(std::move(sink));
}

size_t Master::poll() {
  const size_t events = link_.poll();

  if (startRequest_ != nullptr && startRequest_->ready()) {
    if (startRequest_->ok()) {
      started_ = true;
      link_.setKeepAliveEnabled(true);
    } else {
      error_ = startRequest_->error();
      nodeId_ = NodeId{0};
    }
    startRequest_ = nullptr;
  }
  stepEdsJob();
  return events;
}

//=========================================================================//
// EDS: настройка узла                                                      //
//=========================================================================//

// Один PDO из EDS: связь — [base] sub1 (COB-ID), sub2 (тип передачи),
// sub5 (event timer, TPDO); mapping — [base+0x200]. end = список закончился
// (секции sub1 нет). false при end или когда PDO пропускается.
bool Master::edsPdo(const EdsFile &eds, uint16_t base, PdoDirection dir, PdoMapping &m, bool &end) {
  end = false;
  m = PdoMapping{};
  m.direction = dir;

  char name[32];
  std::snprintf(name, sizeof(name), "%04xsub1", base);
  uint32_t cobId = 0;
  if (!eds.number(name, "DefaultValue", cobId)) {
    end = true;
    return false;
  }
  if (cobId == 0 || cobId > kEdsMaxCobId)
    return false;  // PDO выключен или COB-ID вне 11 бит
  m.cobId = CobId{static_cast<uint16_t>(cobId)};

  std::snprintf(name, sizeof(name), "%04xsub2", base);
  uint32_t txType = 0;
  m.txType = eds.number(name, "DefaultValue", txType) ? static_cast<uint8_t>(txType) : 0xFF;

  if (dir == PdoDirection::Tx) {
    std::snprintf(name, sizeof(name), "%04xsub5", base);
    uint32_t timer = 0;
    if (!eds.number(name, "DefaultValue", timer))
      timer = 0;
    m.eventTimer = static_cast<uint16_t>(timer);
  }

  const uint16_t mapBase = static_cast<uint16_t>(base + 0x200);
  std::snprintf(name, sizeof(name), "%04xsub0", mapBase);
  uint32_t count = 0;
  if (eds.number(name, "DefaultValue", count) && count >= 1 && count <= 8) {
    for (uint32_t j = 1; j <= count; j++) {
      std::snprintf(name, sizeof(name), "%04xsub%u", mapBase, j);
      uint32_t v = 0;
      if (!eds.number(name, "DefaultValue", v))
        break;  // запись не разобралась — PDO ставится с тем, что есть
      m.entries.push_back(v);
    }
  }
  return true;
}

Request &Master::installPdoFrame(NodeId node, const PdoMapping &m) {
  Bytes p;
  putLe16(p, m.cobId.value);
  p.push_back(static_cast<uint8_t>(m.direction));
  putLe16(p, m.number);
  p.push_back(m.txType);
  putLe16(p, m.eventTimer);
  p.push_back(static_cast<uint8_t>(m.entries.size()));
  for (const uint32_t e : m.entries)
    putLe32(p, e);
  return link_.send(Cmd::InstallPdoList, IdKind::Node, node.value, p);
}

Request *Master::configureFromEds(NodeId id, const EdsFile &eds, milliseconds delay, milliseconds responseTimeout) {
  error_ = Error::None;
  if (!eds.valid() || !id.valid()) {
    error_ = Error::InvalidArgument;
    return nullptr;
  }
  if (!started_) {
    error_ = Error::NotStarted;
    return nullptr;
  }
  if (edsJob_ != nullptr) {
    error_ = Error::Busy;
    return nullptr;
  }
  Request *handle = link_.begin();
  if (handle == nullptr) {
    error_ = Error::PoolExhausted;
    return nullptr;
  }
  edsJob_ = std::make_unique<EdsJob>();
  edsJob_->handle = handle;
  edsJob_->eds = &eds;
  edsJob_->node = id;
  edsJob_->delay = delay;
  edsJob_->responseTimeout = responseTimeout;
  return handle;
}

void Master::finishEds(EdsJob &job, Error error, uint8_t status) {
  link_.complete(*job.handle, error, status);
  edsJob_.reset();  // после этого job больше не трогать
}

bool Master::nextEdsStep(EdsJob &job, Request **next) {
  *next = nullptr;
  Node n = node(job.node);

  // Каждый шаг сам переводит job.step; шаги без команды выполняются подряд.
  switch (job.step) {
    case 0:
      *next = &addNode(job.node, job.delay, job.responseTimeout);
      job.step = 1;
      break;

    case 1: {
      // Секция [1000] обязательна: её нет — файл не EDS устройства.
      std::string deviceType;
      if (!job.eds->value("1000", "DefaultValue", deviceType)) {
        finishEds(job, Error::InvalidArgument, 0);
        return false;
      }
      *next = &n.nmt(NmtCommand::Start);
      job.step = 2;
      break;
    }

    case 2: {  // [1005] SYNC COB-ID -> список мастера; секция необязательна
      job.step = 3;
      std::string s;
      if (!job.eds->value("1005", "DefaultValue", s))
        break;
      uint32_t v = 0;
      if (!job.eds->number("1005", "DefaultValue", v)) {
        finishEds(job, Error::InvalidArgument, 0);
        return false;
      }
      *next = &n.listSyncId(CobId{static_cast<uint16_t>(v)});
      break;
    }

    case 3: {  // [1014] EMCY COB-ID -> список мастера; 0 или > 0x7FF — пропустить
      job.step = 4;
      std::string s;
      if (!job.eds->value("1014", "DefaultValue", s))
        break;
      uint32_t v = 0;
      if (!job.eds->number("1014", "DefaultValue", v)) {
        finishEds(job, Error::InvalidArgument, 0);
        return false;
      }
      if (v >= 1 && v <= kEdsMaxCobId)
        *next = &n.listEmcyId(CobId{static_cast<uint16_t>(v)});
      break;
    }

    case 4:    // RPDO: [1400+i], mapping [1600+i]
    case 5: {  // TPDO: [1800+i], mapping [1A00+i]
      const PdoDirection dir = job.step == 4 ? PdoDirection::Rx : PdoDirection::Tx;
      const uint16_t i = job.pdoIndex;
      const uint16_t base = static_cast<uint16_t>((job.step == 4 ? 0x1400 : 0x1800) + i);
      PdoMapping m;
      bool end = false;
      const bool has = edsPdo(*job.eds, base, dir, m, end);
      if (end || i + 1 >= kEdsMaxPdoCount) {  // список закончился — к следующему
        job.step++;
        job.pdoIndex = 0;
      } else {
        job.pdoIndex = static_cast<uint16_t>(i + 1);
      }
      if (has) {
        m.number = static_cast<uint16_t>(i + 1);
        *next = &installPdoFrame(job.node, m);
      }
      break;
    }

    default:
      finishEds(job, Error::None, 0);
      return false;
  }
  return true;
}

void Master::stepEdsJob() {
  if (edsJob_ == nullptr)
    return;
  for (;;) {
    EdsJob &job = *edsJob_;

    // Оценить завершённый подзапрос.
    if (job.sub != nullptr) {
      if (!job.sub->ready())
        return;  // ждём ответ устройства
      const bool ok = job.sub->ok();
      const Error err = job.sub->error();
      const uint8_t st = job.sub->status();
      job.sub->release();
      job.sub = nullptr;
      if (!ok) {
        finishEds(job, err, st);
        return;
      }
    }

    // Выполнить шаги, пока один из них не отправит команду.
    Request *next = nullptr;
    if (!nextEdsStep(job, &next))
      return;  // цепочка завершена
    if (next == nullptr)
      continue;
    job.sub = next;
  }
}

//=========================================================================//
// Node                                                                     //
//=========================================================================//

Request &Node::nmt(NmtCommand command) {
  return master_.send(Cmd::NmtChangeState, IdKind::Node, id_.value, Bytes{static_cast<uint8_t>(command)});
}

Request &Node::nmtState(NmtState &out) {
  return onOk(master_.send(Cmd::NmtGetState, IdKind::Node, id_.value), [&out](Request &r) {
    if (!r.data().empty())
      out = static_cast<NmtState>(r.data()[0]);
  });
}

Request &Node::startHeartbeat(milliseconds produceTime, milliseconds consumeTime) {
  Bytes p;
  putLe16(p, static_cast<uint16_t>(produceTime.count()));
  putLe16(p, static_cast<uint16_t>(consumeTime.count()));
  return master_.send(Cmd::NmtHeartbeat, IdKind::Node, id_.value, p);
}

Request &Node::startGuarding(milliseconds guardTime, uint8_t lifeTime) {
  Bytes p;
  putLe16(p, static_cast<uint16_t>(guardTime.count()));
  p.push_back(lifeTime);
  return master_.send(Cmd::NmtGuarding, IdKind::Node, id_.value, p);
}

SdoObject Node::sdo(uint16_t index, uint8_t sub) const {
  return SdoObject(master_, id_, ObjectIndex{index, sub});
}

Request &Node::setResponseTiming(milliseconds delay, milliseconds responseTimeout) {
  Bytes p;
  putLe16(p, static_cast<uint16_t>(delay.count()));
  putLe16(p, static_cast<uint16_t>(responseTimeout.count()));
  return master_.send(Cmd::DelayAndResponseTimeout, IdKind::Node, id_.value, p);
}

namespace {

Bytes cobParams(CobId cobId) {
  Bytes p;
  putLe16(p, cobId.value);
  return p;
}

}  // namespace

Request &Node::listSyncId(CobId cobId) {
  return master_.send(Cmd::SetSyncList, IdKind::Node, id_.value, cobParams(cobId));
}

Request &Node::setSyncId(CobId cobId) {
  return master_.send(Cmd::ChangeSyncId, IdKind::Node, id_.value, cobParams(cobId));
}

Request &Node::syncId(CobId &out) {
  return onOk(master_.send(Cmd::GetSyncId, IdKind::Node, id_.value), [&out](Request &r) {
    if (r.data().size() >= 2)
      out = CobId{getLe16(r.data().data())};
  });
}

Request &Node::listEmcyId(CobId cobId) {
  return master_.send(Cmd::SetEmcyList, IdKind::Node, id_.value, cobParams(cobId));
}

Request &Node::setEmcyId(CobId cobId) {
  return master_.send(Cmd::ChangeEmcyId, IdKind::Node, id_.value, cobParams(cobId));
}

Request &Node::emcyId(CobId &out) {
  return onOk(master_.send(Cmd::GetEmcyId, IdKind::Node, id_.value), [&out](Request &r) {
    if (r.data().size() >= 2)
      out = CobId{getLe16(r.data().data())};
  });
}

Request &Node::lastEmcy(EmcyEvent &out) {
  // Link уже снял флаг IsNew: data() — 8 байт EMCY.
  return onOk(master_.send(Cmd::ReadLastEmcy, IdKind::Node, id_.value), [&out, id = id_](Request &r) {
    out.node = id;
    const size_t n = r.data().size() < out.data.size() ? r.data().size() : out.data.size();
    for (size_t i = 0; i < n; i++)
      out.data[i] = r.data()[i];
  });
}

Request &Node::pdoIds(PdoDirection direction, std::vector<CobId> &out) {
  const Cmd cmd = direction == PdoDirection::Rx ? Cmd::GetRxPdoId : Cmd::GetTxPdoId;
  return onOk(master_.send(cmd, IdKind::Node, id_.value), [&out](Request &r) {
    out.clear();
    for (size_t i = 0; i + 1 < r.data().size(); i += 2)
      out.push_back(CobId{getLe16(r.data().data() + i)});
  });
}

Request &Node::installPdo(const PdoMapping &mapping) {
  if (mapping.entries.size() > PdoMapping::kMaxEntries)
    return master_.link().reject(Error::LimitExceeded, Cmd::InstallPdoList);
  return master_.installPdoFrame(id_, mapping);
}

Request &Node::removePdo(CobId cobId, uint8_t entry) {
  Bytes p = cobParams(cobId);
  p.push_back(entry);
  return master_.send(Cmd::RemovePdoList, IdKind::Node, id_.value, p);
}

Request &Node::definePdoEntry(CobId cobId, PdoDirection dir, uint8_t entry, uint32_t value) {
  // В кадр идёт node-id, запись ожидания и отмена — по COB-ID.
  Bytes p = cobParams(cobId);
  p.push_back(static_cast<uint8_t>(dir));
  p.push_back(entry);
  putLe32(p, value);
  // В кадр идёт node-id, запись ожидания и отмена — по COB-ID.
  return master_.link().send(Cmd::DynamicPdo, IdKind::Node, id_.value, p, cobId.value);
}

//=========================================================================//
// SdoObject                                                               //
//=========================================================================//

Request &SdoObject::read(Bytes &out) {
  Bytes p;
  putLe16(p, index_.index);
  p.push_back(index_.sub);
  // Link уже отрезал заголовок [flag][idx][sub]; abort -> Error::Aborted.
  return onOk(master_.send(Cmd::SdoRead, IdKind::Node, node_.value, p), [&out](Request &r) { out = r.data(); });
}

Request &SdoObject::write(const Bytes &data) {
  if (data.size() > kMaxSdoWrite)
    return master_.link().reject(Error::LimitExceeded, Cmd::SdoWrite);
  Bytes p;
  putLe16(p, index_.index);
  p.push_back(index_.sub);
  putLe16(p, static_cast<uint16_t>(data.size()));
  p.insert(p.end(), data.begin(), data.end());
  return master_.send(Cmd::SdoWrite, IdKind::Node, node_.value, p);
}

Request &SdoObject::abort(uint32_t code) {
  Bytes p;
  putLe16(p, index_.index);
  p.push_back(index_.sub);
  putLe32(p, code);
  return master_.send(Cmd::SdoAbort, IdKind::Node, node_.value, p);
}

//=========================================================================//
// Pdo                                                                      //
//=========================================================================//

Request &Pdo::readLast(Bytes &out) {
  return onOk(master_.send(Cmd::GetPdoLastData, IdKind::Cob, cobId_.value), [&out](Request &r) { out = r.data(); });
}

namespace {

// Кадр класса 0x30: {LE16(cobid), Offset, DLen, данные, tail}.
// (Буфер собирается push_back/insert: init-list с последующим insert даёт
// ложное срабатывание -Warray-bounds на -O3 в GCC 12.)
Bytes pdoWriteParams(const Bytes &data, uint8_t offset, uint8_t tail) {
  Bytes p;
  p.reserve(data.size() + 3);
  p.push_back(offset);
  p.push_back(static_cast<uint8_t>(data.size()));
  p.insert(p.end(), data.begin(), data.end());
  p.push_back(tail);
  return p;
}

Bytes makeFrame(uint8_t cmd, uint16_t cobId, const Bytes &params) {
  Bytes f;
  f.reserve(params.size() + 5);
  f.push_back(kFrameMark);
  f.push_back(static_cast<uint8_t>(3 + params.size()));
  f.push_back(cmd);
  putLe16(f, cobId);
  f.insert(f.end(), params.begin(), params.end());
  return f;
}

}  // namespace

Request &Pdo::write(const Bytes &data, uint8_t offset) {
  return master_.send(Cmd::PdoWrite, IdKind::Cob, cobId_.value, pdoWriteParams(data, offset, 0x00));
}

bool Pdo::writeFast(const Bytes &data, uint8_t offset) {
  return master_.link().writeRaw(
      makeFrame(static_cast<uint8_t>(Cmd::PdoWrite), cobId_.value, pdoWriteParams(data, offset, 0x01)));
}

Request &Pdo::remote(Bytes &out) {
  return onOk(master_.send(Cmd::PdoRemote, IdKind::Cob, cobId_.value, Bytes{0x00}), [&out](Request &r) { out = r.data(); });
}

bool Pdo::remoteFast() {
  return master_.link().writeRaw(makeFrame(static_cast<uint8_t>(Cmd::PdoRemote), cobId_.value, Bytes{0x01}));
}

Request &Pdo::setTxType(uint8_t txType) {
  return master_.send(Cmd::PdoTxType, IdKind::Cob, cobId_.value, Bytes{txType});
}

Request &Pdo::setEventTimer(milliseconds timer) {
  Bytes p;
  putLe16(p, static_cast<uint16_t>(timer.count()));
  return master_.send(Cmd::PdoEventTimer, IdKind::Cob, cobId_.value, p);
}

Request &Pdo::setInhibitTime(milliseconds time) {
  Bytes p;
  putLe16(p, static_cast<uint16_t>(time.count()));
  return master_.send(Cmd::PdoInhibitTime, IdKind::Cob, cobId_.value, p);
}

Request &Pdo::setUsedEntries(uint8_t entry) {
  return master_.send(Cmd::PdoUseEntry, IdKind::Cob, cobId_.value, Bytes{entry});
}

Request &Pdo::changeId(CobId newId) {
  Bytes p;
  putLe16(p, cobId_.value);
  putLe16(p, newId.value);
  // Кадр без id-байта; запись и отмена — по новому COB-ID (класс 0x32 COB-ID-овый).
  return master_.link().send(Cmd::ChangePdoId, IdKind::None, newId.value, p);
}

Request &Pdo::info(PdoMapping &out) {
  // Ответ: [LE16(PDONo)][RxTx][TxType][LE16(EventTimer)][EntryCnt][map × LE32]
  return onOk(master_.send(Cmd::GetPdoMapInfo, IdKind::Cob, cobId_.value), [&out, cob = cobId_](Request &r) {
    const Bytes &d = r.data();
    if (d.size() < 7)
      return;
    out = PdoMapping{};
    out.cobId = cob;
    out.number = getLe16(d.data());
    out.direction = static_cast<PdoDirection>(d[2]);
    out.txType = d[3];
    out.eventTimer = getLe16(d.data() + 4);
    const uint8_t cnt = d[6];
    if (d.size() < 7 + static_cast<size_t>(cnt) * 4)
      return;
    for (size_t i = 0; i < cnt; i++)
      out.entries.push_back(getLe32(d.data() + 7 + i * 4));
  });
}

}  // namespace cpm
