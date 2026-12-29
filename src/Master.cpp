//=========================================================================//
// ФАСАД (реализация): Master, Node, Pdo, SdoObject                         //
//=========================================================================//
// Почти каждый метод — собрать параметры по таблице команд (protocol.md §4)
// и вернуть Master::send(). Результат читается у готового запроса:
// Request::get(out) (cpm/Decode.hpp).
//
// Составных операций в фасаде нет: configureFromEds только запускает
// EdsSequence (cpm/EdsSequence.hpp), а poll() двигает её наравне с прочими
// запросами канала.

#include "cpm/Master.hpp"

#include "cpm/ByteOrder.hpp"
#include "cpm/Decode.hpp"
#include "cpm/Error.hpp"
#include "cpm/Frame.hpp"

namespace cpm {

namespace {

constexpr std::uint8_t kAddModeManual = 2;
constexpr std::size_t kEmcyLen = 8;

std::uint16_t toLe16Param(milliseconds ms) {
  return static_cast<std::uint16_t>(ms.count());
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

NodeStatus Node::status() const {
  return master.nodeStatus(self);
}

bool Node::alive() const {
  return master.nodeStatus(self).alive;
}
Pdo::Pdo(Master &owner, CobId id) : master(owner), cob(id) {
}
SdoObject::SdoObject(Master &owner, NodeId node, ObjectIndex idx) : master(owner), nodeId(node), obj(idx) {
}

//=========================================================================//
// Master                                                                   //
//=========================================================================//

Master::Master(Link &link) : channel(link), edsSequence(link) {
  // Мастер сам получает от канала события и завершённые запросы — статус узлов
  // обновляется без участия пользователя; приёмник пользователя (если есть) вызывается после обновления.
  channel.setRequestObserver(&Master::onRequestDoneThunk, this);
  channel.setEventSink(&Master::onEventThunk, this);
}

Request Master::send(Cmd cmd, IdKind kind, std::uint16_t id, DataView params, std::uint16_t matchId) {
  Request result;
  if (!isStarted) {
    result = channel.reject(Error::NotStarted, cmd);
  } else {
    result = channel.send(cmd, kind, id, params, matchId);
  }
  return result;
}

Request Master::reject(Error error, Cmd cmd) {
  return channel.reject(error, cmd);
}

bool Master::sendUnconfirmed(Cmd cmd, std::uint16_t cobId, DataView params) {
  Bytes frame;
  bool sent = Frame::command(frame, static_cast<std::uint8_t>(cmd), IdKind::Cob, cobId, params);
  if (sent) {
    sent = channel.writeRaw(DataView(frame));
  }
  return sent;
}

Node Master::node(NodeId id) {
  return Node(*this, id);
}

Pdo Master::pdo(CobId id) {
  return Pdo(*this, id);
}

Request Master::start(NodeId self, BaudRate baud) {
  lastError = Error::None;
  Request result;
  if (!self.valid()) {
    lastError = Error::InvalidArgument;
    result = channel.reject(lastError, Cmd::InitMaster);
  } else {
    // Рукопожатие "$00M" -> "!007565CPM": синхронно, до ~100 мс, внутри канала.
    lastError = channel.handshake();
    if (lastError != Error::None) {
      result = channel.reject(lastError, Cmd::InitMaster);
    } else {
      Bytes params;
      params.push_back(static_cast<std::uint8_t>(baud));
      result = channel.send(Cmd::InitMaster, IdKind::Node, self.value, DataView(params));
      if (result.ready()) {  // ошибка записи и т.п.
        lastError = result.error();
      } else {
        selfId = self;
        startRequest = result;
      }
    }
  }
  return result;
}

void Master::shutdown() {
  Bytes frame;
  Frame::tagOnly(frame, static_cast<std::uint8_t>(Cmd::Shutdown));
  channel.setKeepAliveEnabled(false);
  channel.abortAll(Error::Cancelled);
  static_cast<void>(channel.writeRaw(DataView(frame)));
  edsSequence.abort();
  nodes = {};
  startRequest = Request{};
  isStarted = false;
}

Request Master::addNode(NodeId id, milliseconds delay, milliseconds responseTimeout) {
  Bytes p;
  p.push_back(kAddModeManual);
  putLe16(p, toLe16Param(delay));
  putLe16(p, toLe16Param(responseTimeout));
  return send(Cmd::AddNode, IdKind::Node, id.value, DataView(p));
}

Request Master::removeNode(NodeId id) {
  return send(Cmd::RemoveNode, IdKind::Node, id.value);
}

Request Master::removeAndResetNode(NodeId id) {
  return send(Cmd::RemoveAndResetNode, IdKind::Node, id.value);
}

Request Master::scan() {
  Bytes p;  // весь диапазон 1..127
  p.push_back(0);
  p.push_back(0);
  Request r = send(Cmd::ScanNode, IdKind::None, 0, DataView(p));
  return r;
}

Request Master::nodeList() {
  Request r = send(Cmd::GetNodeList, IdKind::None, 0);
  return r;
}

Request Master::firmwareVersion() {
  Request r = send(Cmd::GetFirmwareVersion, IdKind::None, 0);
  return r;
}

Request Master::setListenOnly(bool enable) {
  Bytes p;
  p.push_back(static_cast<std::uint8_t>(enable ? 1 : 0));
  return send(Cmd::SetMasterMode, IdKind::None, 0, DataView(p));
}

Request Master::masterMode() {
  Request r = send(Cmd::GetMasterMode, IdKind::None, 0);
  return r;
}

Request Master::canStatus() {
  Request r = send(Cmd::GetCanStatus, IdKind::Node, 0);
  return r;
}

Request Master::sendSync(CobId cobId, milliseconds period, std::uint32_t times) {
  Bytes p;
  putLe16(p, toLe16Param(period));
  putLe32(p, times);
  return send(Cmd::SendSyncMsg, IdKind::Cob, cobId.value, DataView(p));
}

Request Master::setPdoRemotePolling(const FixedArray<CobId, kMaxPdosPerPolling> &cobIds, milliseconds period) {
  Request result;
  const std::size_t n = cobIds.size();
  if (n == 0 || n > kMaxPdosPerPolling) {
    result = channel.reject(Error::InvalidArgument, Cmd::SetPdoRemotePolling);
  } else {
    Bytes p;
    p.push_back(static_cast<std::uint8_t>(n));
    for (std::size_t i = 0; i < n; i++) {
      putLe16(p, cobIds[i].value);
    }
    putLe16(p, toLe16Param(period));
    result = send(Cmd::SetPdoRemotePolling, IdKind::None, 0, DataView(p));
  }
  return result;
}

Request Master::readPdos(PdoRead &io) {
  Request result;
  const std::size_t n = io.cobIds.size();
  if (n == 0 || n > kMaxPdosPerRead) {
    result = channel.reject(Error::InvalidArgument, Cmd::GetMultiPdoData);
  } else {
    // (PDOCnt > 25 отсекается здесь, LEN кадра всегда согласован с телом)
    Bytes p;
    p.push_back(static_cast<std::uint8_t>(n));
    for (std::size_t i = 0; i < n; i++) {
      putLe16(p, io.cobIds[i].value);
    }
    io.results.clear();
    result = send(Cmd::GetMultiPdoData, IdKind::None, 0, DataView(p));
  }
  return result;
}

void Master::setEventSink(EventSink sink, void *ctx) {
  userEventSink = sink;
  userEventCtx = ctx;
}

NodeStatus Master::nodeStatus(NodeId id) const {
  NodeStatus result;
  if (id.valid() && id.value >= 1) {
    result = nodes[id.value];
  }
  return result;
}

void Master::onEventThunk(const Event &e, void *ctx) {
  static_cast<Master *>(ctx)->onEvent(e);
}

void Master::onRequestDoneThunk(Request &r, void *ctx) {
  static_cast<Master *>(ctx)->onRequestDone(r);
}

void Master::onEvent(const Event &e) {
  if (e.node.value >= 1 && e.node.value <= 127) {
    NodeStatus &st = nodes[e.node.value];
    switch (e.kind) {
      case EventKind::BootUp:
        st.known = true;
        st.alive = true;
        st.bootCount++;
        break;
      case EventKind::NmtError:
        st.alive = false;
        st.nmt = NmtState::Unknown;
        break;
      case EventKind::Emcy:
        st.known = true;
        st.emcySeen = true;
        st.emcy.node = e.node;
        for (std::size_t i = 0; i < kEmcyLen && i < e.data.size(); i++) {
          st.emcy.data[i] = e.data[i];
        }
        break;
      default:
        break;  // slave-режим мастера — не о подчинённом узле
    }
  }
  if (userEventSink != nullptr) {
    userEventSink(e, userEventCtx);
  }
}

void Master::onRequestDone(Request &r) {
  if (r.slot != nullptr && r.ok() && r.slot->idKind == IdKind::Node && r.slot->id >= 1 && r.slot->id <= 127) {
    NodeStatus &st = nodes[r.slot->id];
    const Cmd cmd = r.slot->cmd;
    if (cmd == Cmd::RemoveNode || cmd == Cmd::RemoveAndResetNode) {
      st = NodeStatus{};
    } else {
      st.known = true;  // узел ответил — на связи
      st.alive = true;
      NmtState nmt = NmtState::Unknown;
      EmcyEvent emcy;
      if (cmd == Cmd::NmtGetState && r.get(nmt)) {
        st.nmt = nmt;
      } else if (cmd == Cmd::ReadLastEmcy && r.get(emcy)) {
        st.emcySeen = true;
        st.emcy = emcy;
      } else {
        // прочие ответы узла говорят лишь о том, что он на связи
      }
    }
  }
}

std::size_t Master::poll() {
  const std::size_t events = channel.poll();

  if (startRequest.link != nullptr) {
    if (startRequest.state() == Request::State::Free) {
      // запрос start() освободили до ответа — сеанс не открыт
      lastError = Error::Cancelled;
      selfId = NodeId{0};
      startRequest = Request{};
    } else if (startRequest.ready()) {
      if (startRequest.ok()) {
        isStarted = true;
        channel.setKeepAliveEnabled(true);
      } else {
        lastError = startRequest.error();
        selfId = NodeId{0};
      }
      startRequest = Request{};
    }
  }
  edsSequence.step();
  return events;
}

//=========================================================================//
// EDS: настройка узла                                                      //
//=========================================================================//

Request Master::installPdoFrame(NodeId node, const PdoMapping &m) {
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

Request Master::configureFromEds(NodeId id, const EdsFile &eds, milliseconds delay, milliseconds responseTimeout) {
  lastError = Error::None;
  Request result;
  if (!eds.valid() || !id.valid()) {
    lastError = Error::InvalidArgument;
  } else if (!isStarted) {
    lastError = Error::NotStarted;
  } else if (edsSequence.active()) {
    lastError = Error::Busy;
  } else {
    const Request *handle = edsSequence.start(*this, id, eds, delay, responseTimeout);
    if (handle == nullptr) {
      lastError = Error::PoolExhausted;
    } else {
      result = *handle;
    }
  }
  if (result.slot == nullptr) {
    result = channel.reject(lastError, static_cast<Cmd>(0));  // класс 0 — как у ручного запроса
  }
  return result;
}

//=========================================================================//
// Node                                                                     //
//=========================================================================//

Request Node::nmt(NmtCommand command) {
  Bytes p;
  p.push_back(static_cast<std::uint8_t>(command));
  return master.send(Cmd::NmtChangeState, IdKind::Node, self.value, DataView(p));
}

Request Node::nmtState() {
  Request r = master.send(Cmd::NmtGetState, IdKind::Node, self.value);
  return r;
}

Request Node::startHeartbeat(milliseconds produceTime, milliseconds consumeTime) {
  Bytes p;
  putLe16(p, toLe16Param(produceTime));
  putLe16(p, toLe16Param(consumeTime));
  return master.send(Cmd::NmtHeartbeat, IdKind::Node, self.value, DataView(p));
}

Request Node::startGuarding(milliseconds guardTime, std::uint8_t lifeTime) {
  Bytes p;
  putLe16(p, toLe16Param(guardTime));
  p.push_back(lifeTime);
  return master.send(Cmd::NmtGuarding, IdKind::Node, self.value, DataView(p));
}

SdoObject Node::sdo(std::uint16_t index, std::uint8_t sub) const {
  return SdoObject(master, self, ObjectIndex{index, sub});
}

Request Node::setResponseTiming(milliseconds delay, milliseconds responseTimeout) {
  Bytes p;
  putLe16(p, toLe16Param(delay));
  putLe16(p, toLe16Param(responseTimeout));
  return master.send(Cmd::DelayAndResponseTimeout, IdKind::Node, self.value, DataView(p));
}

Request Node::listSyncId(CobId cobId) {
  return master.send(Cmd::SetSyncList, IdKind::Node, self.value, DataView(cobParams(cobId)));
}

Request Node::setSyncId(CobId cobId) {
  return master.send(Cmd::ChangeSyncId, IdKind::Node, self.value, DataView(cobParams(cobId)));
}

Request Node::syncId() {
  Request r = master.send(Cmd::GetSyncId, IdKind::Node, self.value);
  return r;
}

Request Node::listEmcyId(CobId cobId) {
  return master.send(Cmd::SetEmcyList, IdKind::Node, self.value, DataView(cobParams(cobId)));
}

Request Node::setEmcyId(CobId cobId) {
  return master.send(Cmd::ChangeEmcyId, IdKind::Node, self.value, DataView(cobParams(cobId)));
}

Request Node::emcyId() {
  Request r = master.send(Cmd::GetEmcyId, IdKind::Node, self.value);
  return r;
}

Request Node::lastEmcy() {
  Request r = master.send(Cmd::ReadLastEmcy, IdKind::Node, self.value);
  return r;
}

Request Node::pdoIds(PdoDirection direction) {
  const Cmd cmd = direction == PdoDirection::Rx ? Cmd::GetRxPdoId : Cmd::GetTxPdoId;
  Request r = master.send(cmd, IdKind::Node, self.value);
  return r;
}

Request Node::installPdo(const PdoMapping &mapping) {
  Request result;
  if (mapping.entries.size() > kMaxPdoEntries) {
    result = master.reject(Error::LimitExceeded, Cmd::InstallPdoList);
  } else {
    result = master.installPdoFrame(self, mapping);
  }
  return result;
}

Request Node::removePdo(CobId cobId, std::uint8_t entry) {
  Bytes p = cobParams(cobId);
  p.push_back(entry);
  return master.send(Cmd::RemovePdoList, IdKind::Node, self.value, DataView(p));
}

Request Node::definePdoEntry(CobId cobId, PdoDirection dir, std::uint8_t entry, std::uint32_t value) {
  // В кадр идёт node-id, запись ожидания и отмена — по COB-ID.
  Bytes p = cobParams(cobId);
  p.push_back(static_cast<std::uint8_t>(dir));
  p.push_back(entry);
  putLe32(p, value);
  return master.send(Cmd::DynamicPdo, IdKind::Node, self.value, DataView(p), cobId.value);
}

//=========================================================================//
// SdoObject                                                               //
//=========================================================================//

Request SdoObject::read() {
  Bytes p;
  putLe16(p, obj.index);
  p.push_back(obj.sub);
  // Link уже отрезал заголовок [flag][idx][sub]; abort -> Error::Aborted.
  Request r = master.send(Cmd::SdoRead, IdKind::Node, nodeId.value, DataView(p));
  return r;
}

Request SdoObject::write(DataView data) {
  Request result;
  if (data.size() > kMaxSdoWrite) {
    result = master.reject(Error::LimitExceeded, Cmd::SdoWrite);
  } else {
    Bytes p;
    putLe16(p, obj.index);
    p.push_back(obj.sub);
    putLe16(p, static_cast<std::uint16_t>(data.size()));
    for (std::size_t i = 0; i < data.size(); i++) {
      p.push_back(data[i]);
    }
    result = master.send(Cmd::SdoWrite, IdKind::Node, nodeId.value, DataView(p));
  }
  return result;
}

Request SdoObject::abort(std::uint32_t code) {
  Bytes p;
  putLe16(p, obj.index);
  p.push_back(obj.sub);
  putLe32(p, code);
  return master.send(Cmd::SdoAbort, IdKind::Node, nodeId.value, DataView(p));
}

//=========================================================================//
// Pdo                                                                      //
//=========================================================================//

Request Pdo::readLast() {
  Request r = master.send(Cmd::GetPdoLastData, IdKind::Cob, cob.value);
  return r;
}

Request Pdo::write(DataView data, std::uint8_t offset) {
  return master.send(Cmd::PdoWrite, IdKind::Cob, cob.value, DataView(pdoWriteParams(data, offset, 0x00)));
}

bool Pdo::writeFast(DataView data, std::uint8_t offset) {
  return master.sendUnconfirmed(Cmd::PdoWrite, cob.value, DataView(pdoWriteParams(data, offset, 0x01)));
}

Request Pdo::remote() {
  Bytes p;
  p.push_back(0x00);
  Request r = master.send(Cmd::PdoRemote, IdKind::Cob, cob.value, DataView(p));
  return r;
}

bool Pdo::remoteFast() {
  Bytes p;
  p.push_back(0x01);
  return master.sendUnconfirmed(Cmd::PdoRemote, cob.value, DataView(p));
}

Request Pdo::setTxType(std::uint8_t txType) {
  Bytes p;
  p.push_back(txType);
  return master.send(Cmd::PdoTxType, IdKind::Cob, cob.value, DataView(p));
}

Request Pdo::setEventTimer(milliseconds timer) {
  Bytes p;
  putLe16(p, toLe16Param(timer));
  return master.send(Cmd::PdoEventTimer, IdKind::Cob, cob.value, DataView(p));
}

Request Pdo::setInhibitTime(milliseconds time) {
  Bytes p;
  putLe16(p, toLe16Param(time));
  return master.send(Cmd::PdoInhibitTime, IdKind::Cob, cob.value, DataView(p));
}

Request Pdo::setUsedEntries(std::uint8_t entry) {
  Bytes p;
  p.push_back(entry);
  return master.send(Cmd::PdoUseEntry, IdKind::Cob, cob.value, DataView(p));
}

Request Pdo::changeId(CobId newId) {
  Bytes p;
  putLe16(p, cob.value);
  putLe16(p, newId.value);
  // Кадр без id-байта; запись и отмена — по новому COB-ID (класс 0x32 COB-ID-овый).
  return master.send(Cmd::ChangePdoId, IdKind::None, newId.value, DataView(p));
}

Request Pdo::info() {
  Request r = master.send(Cmd::GetPdoMapInfo, IdKind::Cob, cob.value);
  return r;
}

}  // namespace cpm
