//=========================================================================//
// ТЕСТЫ: Master, Node, Pdo, SdoObject — кадры, декодирование, EDS-цепочка   //
//=========================================================================//

#include "cpm/Master.hpp"

#include "cpm/Eds.hpp"

#include "FakePort.hpp"
#include "test_framework.hpp"

using cpm::Bytes;
using cpm::Cmd;
using cpm::CobId;
using cpm::DataView;
using cpm::EdsFile;
using cpm::Error;
using cpm::EventKind;
using cpm::FixedArray;
using cpm::Link;
using cpm::Master;
using cpm::NmtState;
using cpm::NodeId;
using cpm::PdoMapping;
using cpm::PdoRead;
using cpm::Request;
using cpm::SdoData;
using cpm::test::EventLog;
using cpm::test::FakeDevice;
using cpm::test::FakePort;
using cpm::test::TestCase;
using cpm::test::TestContext;
using namespace cpm::test;
using namespace std::chrono_literals;

namespace {

int e(Error err) {
  return static_cast<int>(err);
}

void deviceStep(void *ctx) {
  static_cast<FakeDevice *>(ctx)->step();
}

struct Rig {
  FakePort port;
  FakeClock clock;
  FakeDevice dev{port};
  Link link{port, clock};
  Master master{link};

  Rig() {
    port.openFlag = true;
    clock.onSleep = &deviceStep;
    clock.ctx = &dev;
  }

  bool start(NodeId self = NodeId{0}) {
    Request r = master.start(self, cpm::BaudRate::k125k);
    settle(r);
    r.release();
    return master.started();
  }

  void spin(std::size_t n = 1) {
    for (std::size_t i = 0; i < n; i++) {
      master.poll();
      dev.step();
      clock.ms++;
    }
  }

  // Дождаться готовности и разобрать ответ.
  template <typename T>
  Request &take(Request &r, T &out) {
    settle(r);
    static_cast<void>(r.get(out));
    return r;
  }

  // То же для временного дескриптора: g.take(master.x(), out).
  template <typename T>
  Request take(Request &&r, T &out) {
    Request v = r;
    take(v, out);
    return v;
  }

  Request &settle(Request &r, std::size_t max = 200) {
    std::size_t turns = 0;
    while (!r.ready() && turns < max) {
      spin();
      turns++;
    }
    return r;
  }

  // То же для временного дескриптора: g.settle(master.x()).
  Request settle(Request &&r, std::size_t max = 200) {
    Request v = r;
    settle(v, max);
    return v;
  }
};

// Печать команд устройства (для разбора провалов сравнения).
void dump(const char *what, const FakeDevice &dev) {
  std::printf("  %s (%u):", what, static_cast<unsigned>(dev.commands.size()));
  for (std::size_t i = 0; i < dev.commands.size(); i++) {
    std::printf(" |");
    for (std::size_t j = 0; j < dev.commands[i].size(); j++) {
      std::printf(" %02X", static_cast<unsigned>(dev.commands[i][j]));
    }
  }
  std::printf("\n");
}

const char *kEds =
    "[1000]\n"
    "ParameterName=Device Type\n"
    "DefaultValue=0x00010191\n"
    "\n"
    "[1005]\n"
    "DefaultValue=0x80\n"
    "\n"
    "[1014]\n"
    "DefaultValue=0x80+$NODEID\n"
    "\n"
    "[1400]\n"
    "SubNumber=5\n"
    "[1400sub1]\n"
    "DefaultValue=$NODEID+0x200\n"
    "[1400sub2]\n"
    "DefaultValue=255\n"
    "[1600sub0]\n"
    "DefaultValue=2\n"
    "[1600sub1]\n"
    "DefaultValue=0x60000108\n"
    "[1600sub2]\n"
    "DefaultValue=0x60100208\n"
    "\n"
    "[1800sub1]\n"
    "DefaultValue=0x180+$NODEID\n"
    "[1800sub2]\n"
    "DefaultValue=254\n"
    "[1800sub5]\n"
    "DefaultValue=100\n"
    "[1A00sub0]\n"
    "DefaultValue=1\n"
    "[1A00sub1]\n"
    "DefaultValue=0x20000010\n"
    "[1801sub2]\n"
    "DefaultValue=254\n";  // sub1 нет — конец списка TPDO

bool parseEds(const char *text, EdsFile &eds, NodeId node) {
  return EdsFile::parse(text, cpm::viewOfCString(text, cpm::kEdsTextMax).size(), node, eds);
}

// --- start / shutdown ------------------------------------------------------

void masterStartHandshakeAndInit(TestContext &t) {
  Rig g;
  check(t, !g.master.started(), "до start не запущен");
  check(t, g.start(NodeId{5}), "start прошёл");
  check(t, g.master.started(), "запущен");
  checkEq<int>(t, g.master.nodeId().value, 5, "node-id мастера");
  checkEq<int>(t, g.dev.handshakes, 1, "одно рукопожатие");
  check(t, g.dev.last(0x02) != nullptr && *g.dev.last(0x02) == bytes({0x02, 0x05, 0x03}), "node 5, 125k");
  check(t, g.link.keepAliveEnabled(), "keep-alive включён");
}

struct HandshakeFeeder {
  FakePort *port = nullptr;
};

void feedHandshakeReply(void *ctx) {
  FakePort &port = *static_cast<HandshakeFeeder *>(ctx)->port;
  if (!port.writes.empty() && port.writes[0].size() == 5) {
    port.feed(DataView(bytes({'!', '0', '0', '7', '5', '6', '5', 'C', 'P', 'M', '\r', '\n'})));
  }
  port.writes.clear();
}

void masterStartWritesHandshakeThenInit(TestContext &t) {
  FakePort port;
  FakeClock clock;
  Link link{port, clock};
  Master m{link};
  HandshakeFeeder feeder;
  feeder.port = &port;
  port.openFlag = true;
  clock.onSleep = &feedHandshakeReply;
  clock.ctx = &feeder;
  check(t, m.start(NodeId{0}, cpm::BaudRate::k1000k).slot != nullptr, "start прошёл");
  checkEq<std::size_t>(t, port.writes.size(), 2, "InitMaster и кадр отмены");  // InitMaster и кадр отмены
  check(t, port.writes.size() == 2 && port.writes[0] == bytes({0x3A, 0x03, 0x02, 0x00, 0x07}), "node 0, 1000k");
  check(t, port.writes.size() == 2 && port.writes[1] == bytes({0x3A, 0x03, 0x60, 0x02, 0x00}), "отмена InitMaster");
}

void masterStartHandshakeFailsWhenDeviceSilent(TestContext &t) {
  Rig g;
  g.clock.onSleep = nullptr;  // на рукопожатие никто не отвечает
  Request r = g.master.start(NodeId{0}, cpm::BaudRate::k125k);
  check(t, r.slot == nullptr && r.ready(), "start вернул готовый запрос без слота");
  checkEq<int>(t, e(r.error()), e(Error::HandshakeFailed), "HandshakeFailed у запроса");
  checkEq<int>(t, e(g.master.error()), e(Error::HandshakeFailed), "HandshakeFailed");
  check(t, !g.master.started(), "не запущен");
}

void masterStartRejectsInvalidNode(TestContext &t) {
  Rig g;
  Request r = g.master.start(NodeId{200}, cpm::BaudRate::k125k);
  check(t, r.slot == nullptr && r.ready(), "start вернул готовый запрос без слота");
  checkEq<int>(t, e(r.error()), e(Error::InvalidArgument), "InvalidArgument");
}

void masterNotStartedRejectsCommands(TestContext &t) {
  Rig g;
  Request r = g.master.addNode(NodeId{5});
  check(t, r.ready(), "сразу готов");
  checkEq<int>(t, e(r.error()), e(Error::NotStarted), "NotStarted");
  // команды с matchId и без id-байта идут тем же путём через Master::send
  Request entry = g.master.node(NodeId{5}).definePdoEntry(CobId{0x201}, cpm::PdoDirection::Rx, 1, 0x60000108);
  checkEq<int>(t, e(entry.error()), e(Error::NotStarted), "definePdoEntry до start");
  Request changed = g.master.pdo(CobId{0x201}).changeId(CobId{0x301});
  checkEq<int>(t, e(changed.error()), e(Error::NotStarted), "changeId до start");
  checkEq<std::size_t>(t, g.port.writes.size(), 0, "ничего не отправлено");
}

void masterShutdown(TestContext &t) {
  Rig g;
  g.start();
  g.dev.answer = false;
  Request pending = g.master.node(NodeId{5}).nmt(cpm::NmtCommand::Start);
  g.master.shutdown();
  check(t, !g.master.started(), "не запущен");
  check(t, !g.link.keepAliveEnabled(), "keep-alive выключен");
  check(t, pending.ready(), "запрос в полёте завершён");
  checkEq<int>(t, e(pending.error()), e(Error::Cancelled), "Cancelled");
  g.dev.step();
  bool sawShutdown = false;
  for (std::size_t i = 0; i < g.dev.raw.size(); i++) {
    sawShutdown = sawShutdown || g.dev.raw[i] == bytes({0x03});
  }
  check(t, sawShutdown, ": 01 03 отправлен");
}

// --- узлы, мастер ----------------------------------------------------------

void masterAddNodeFrame(TestContext &t) {
  Rig g;
  g.start();
  Request r = g.settle(g.master.addNode(NodeId{7}, 50ms, 300ms));
  check(t, r.ok(), "успех");
  check(t, g.dev.last(0x0A) != nullptr && *g.dev.last(0x0A) == bytes({0x0A, 0x07, 0x02, 0x32, 0x00, 0x2C, 0x01}),
        "mode 2, delay 50, timeout 300");
}

void masterFirmwareVersionDecoded(TestContext &t) {
  Rig g;
  g.start();
  Bytes reply = bytes({0x05, 0x00, 0x00, 0x01, 0x02});
  g.dev.on(0x05, &replyBytes, &reply);
  std::uint16_t v = 0;
  Request r = g.take(g.master.firmwareVersion(), v);
  check(t, r.ok(), "успех");
  checkEq<int>(t, v, 0x0201, "версия 0x0201");
}

void masterScanDecodesBitmask(TestContext &t) {
  Rig g;
  g.start();
  Bytes mask;
  for (std::size_t i = 0; i < 16; i++) {
    mask.push_back(0);
  }
  mask[0] = 0x02;  // узел 2
  mask[1] = 0x80;  // узел 16
  mask[8] = 0x01;  // узел 65
  Bytes reply = bytes({0x08, 0x00, 0x00});
  append(reply, DataView(mask));
  g.dev.on(0x08, &replyBytes, &reply);
  FixedArray<NodeId, cpm::kMaxNodeIds> out;
  Request r = g.take(g.master.scan(), out);
  check(t, r.ok(), "успех");
  checkEq<std::size_t>(t, out.size(), 3, "три узла");
  if (out.size() == 3) {
    checkEq<int>(t, out[0].value, 2, "узел 2");
    checkEq<int>(t, out[1].value, 16, "узел 16");
    checkEq<int>(t, out[2].value, 65, "узел 65");
  }
  check(t, g.dev.last(0x08) != nullptr && *g.dev.last(0x08) == bytes({0x08, 0x00, 0x00}), "диапазон 0..0");
}

void masterCanStatusFrameHasZeroId(TestContext &t) {
  Rig g;
  g.start();
  Bytes reply = bytes({0x27, 0x00, 0x00, 0x00, 0x07, 0x00});
  g.dev.on(0x27, &replyBytes, &reply);
  std::uint8_t st = 0xFF;
  Request r = g.take(g.master.canStatus(), st);
  check(t, r.ok(), "успех");
  checkEq<int>(t, st, 0x00, "статус CAN");
  check(t, g.dev.last(0x27) != nullptr && *g.dev.last(0x27) == bytes({0x27, 0x00}), "id 0");
}

void masterPollDueIn(TestContext &t) {
  Rig g;
  const long long never = cpm::milliseconds::max().count();
  checkEq<long long>(t, g.master.pollDueIn().count(), never, "до start — ждать нечего");
  Request r = g.master.start(NodeId{0}, cpm::BaudRate::k125k);
  check(t, r.slot != nullptr, "start прошёл");
  checkEq<long long>(t, g.master.pollDueIn().count(), 1000, "InitMaster в полёте — таймаут");
  g.settle(r);
  const long long due = g.master.pollDueIn().count();
  check(t, due > 0 && due <= 5, "после start — период keep-alive");
  g.master.shutdown();
  checkEq<long long>(t, g.master.pollDueIn().count(), never, "после shutdown — ждать нечего");
}

void masterListenOnlyFrame(TestContext &t) {
  Rig g;
  g.start();
  Request r = g.settle(g.master.setListenOnly(true));
  check(t, r.ok(), "успех");
  check(t, g.dev.last(0x06) != nullptr && *g.dev.last(0x06) == bytes({0x06, 0x01}), ": 02 06 01");
}

void masterSyncAndPollingFrames(TestContext &t) {
  Rig g;
  g.start();
  g.settle(g.master.sendSync(CobId{0x80}, 100ms, 5));
  check(t, g.dev.last(0x39) != nullptr && *g.dev.last(0x39) == bytes({0x39, 0x80, 0x00, 0x64, 0x00, 0x05, 0x00, 0x00, 0x00}),
        "SYNC 0x80, период 100, 5 раз");

  FixedArray<CobId, cpm::kMaxPdosPerPolling> ids;
  ids.push_back(CobId{0x185});
  ids.push_back(CobId{0x205});
  g.settle(g.master.setPdoRemotePolling(ids, 20ms));
  check(t, g.dev.last(0x23) != nullptr && *g.dev.last(0x23) == bytes({0x23, 0x02, 0x85, 0x01, 0x05, 0x02, 0x14, 0x00}),
        "опрос двух PDO каждые 20 мс");

  ids.clear();
  Request bad = g.master.setPdoRemotePolling(ids, 20ms);
  check(t, bad.ready(), "сразу готов");
  checkEq<int>(t, e(bad.error()), e(Error::InvalidArgument), "пустой список — InvalidArgument");
}

void masterReadPdosDecodes(TestContext &t) {
  Rig g;
  g.start();
  // Ответ: [n][IsNew n][DLen n][данные]
  Bytes reply = bytes({0x24, 0x00, 0x00, 0x02, 0x01, 0x00, 0x02, 0x01, 0xAA, 0xBB, 0xCC});
  g.dev.on(0x24, &replyBytes, &reply);
  PdoRead io;
  io.cobIds.push_back(CobId{0x185});
  io.cobIds.push_back(CobId{0x205});
  Request r = g.take(g.master.readPdos(io), io);
  check(t, r.ok(), "успех");
  checkEq<std::size_t>(t, io.results.size(), 2, "две строки");
  if (io.results.size() == 2) {
    checkEq<int>(t, io.results[0].cobId.value, 0x185, "0: COB-ID");
    checkEq<int>(t, io.results[0].isNew, 1, "0: новые");
    check(t, io.results[0].data == bytes({0xAA, 0xBB}), "0: данные");
    checkEq<int>(t, io.results[1].cobId.value, 0x205, "1: COB-ID");
    checkEq<int>(t, io.results[1].isNew, 0, "1: не новые");
    check(t, io.results[1].data == bytes({0xCC}), "1: данные");
  }
  check(t, g.dev.last(0x24) != nullptr && *g.dev.last(0x24) == bytes({0x24, 0x02, 0x85, 0x01, 0x05, 0x02}),
        "запрос двух PDO");
}

void masterEventsReachSink(TestContext &t) {
  Rig g;
  g.start();
  EventLog log;
  g.master.setEventSink(&collectEvent, &log);
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x40, 0x09})))));
  checkEq<std::size_t>(t, g.master.poll(), 1, "одно событие");
  checkEq<std::size_t>(t, log.events.size(), 1, "событие доставлено");
  check(t, log.events.size() == 1 && log.events[0].kind == EventKind::BootUp && log.events[0].node.value == 9,
        "boot-up узла 9");
}

// --- NMT -------------------------------------------------------------------

// События устройства обновляют статус узла; пользовательский приёмник работает.
void nodeStatusFromEvents(TestContext &t) {
  Rig g;
  g.start();
  EventLog log;
  g.master.setEventSink(&collectEvent, &log);
  cpm::Node n = g.master.node(NodeId{7});
  check(t, !n.status().known, "до событий узел не известен");

  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x40, 0x07})))));
  g.master.poll();
  check(t, n.status().known, "boot-up: узел известен");
  check(t, n.alive(), "boot-up: на связи");
  checkEq<std::uint32_t>(t, n.status().bootCount, 1, "boot-up: счётчик 1");

  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x20, 0x07, 0x11, 0x22, 3, 4, 5, 6, 7, 8})))));
  g.master.poll();
  check(t, n.status().emcySeen, "EMCY: запомнено");
  check(t, n.status().emcy.node.value == 7 && n.status().emcy.data[0] == 0x11 && n.status().emcy.data[1] == 0x22,
        "EMCY: узел и данные");
  checkEq<std::uint32_t>(t, n.status().bootCount, 1, "EMCY не меняет счётчик boot-up");

  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x10, 0x07, 0x02})))));
  g.master.poll();
  check(t, !n.alive(), "NMT-error: связи нет");
  check(t, n.status().known, "NMT-error: узел по-прежнему известен");
  checkEq<int>(t, static_cast<int>(n.status().nmt), static_cast<int>(NmtState::Unknown), "NMT-error: состояние неизвестно");
  checkEq<std::size_t>(t, log.events.size(), 3, "пользовательский приёмник получил все три события");

  g.master.shutdown();
  check(t, !n.status().known && !n.status().emcySeen && n.status().bootCount == 0, "shutdown: статус сброшен");
}

// Успешные запросы к узлу говорят о том, что он на связи; NMT-состояние и EMCY
// запоминаются; RemoveNode сбрасывает статус.
void nodeStatusFromRequests(TestContext &t) {
  Rig g;
  g.start();
  cpm::Node n = g.master.node(NodeId{7});
  Bytes nmt = bytes({0x0F, 0x07, 0x00, 5});
  g.dev.on(0x0F, &replyBytes, &nmt);
  g.settle(n.nmtState());
  check(t, n.status().known, "ответ на NMT GetState: узел известен");
  check(t, n.alive(), "ответ на NMT GetState: на связи");
  checkEq<int>(t, static_cast<int>(n.status().nmt), static_cast<int>(NmtState::Operational), "NMT-состояние запомнено");

  Bytes emcy = bytes({0x1B, 0x07, 0x00, 0x01, 9, 8, 7, 6, 5, 4, 3, 2});
  g.dev.on(0x1B, &replyBytes, &emcy);
  g.settle(n.lastEmcy());
  check(t, n.status().emcySeen && n.status().emcy.data[0] == 9, "EMCY из запроса запомнен");

  g.settle(g.master.removeNode(NodeId{7}));
  check(t, !n.status().known && !n.status().emcySeen, "RemoveNode: статус сброшен");

  // Событие другого узла не трогает этот
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x40, 0x09})))));
  g.master.poll();
  check(t, !n.status().known, "boot-up узла 9 не меняет статус узла 7");
  check(t, g.master.node(NodeId{9}).status().known, "boot-up узла 9 отмечен у него");
}

void nodeNmtFramesAndState(TestContext &t) {
  Rig g;
  g.start();
  cpm::Node n = g.master.node(NodeId{7});
  g.settle(n.nmt(cpm::NmtCommand::ResetNode));
  check(t, g.dev.last(0x0E) != nullptr && *g.dev.last(0x0E) == bytes({0x0E, 0x07, 0x81}), "ResetNode");
  Bytes reply = bytes({0x0F, 0x07, 0x00, 5});
  g.dev.on(0x0F, &replyBytes, &reply);
  NmtState st = NmtState::Unknown;
  Request r = g.take(n.nmtState(), st);
  check(t, r.ok(), "успех");
  checkEq<int>(t, static_cast<int>(st), static_cast<int>(NmtState::Operational), "Operational");
}

void nodeHeartbeatAndGuardingFrames(TestContext &t) {
  Rig g;
  g.start();
  cpm::Node n = g.master.node(NodeId{7});
  g.settle(n.startHeartbeat(500ms, 1000ms));
  check(t, g.dev.last(0x0D) != nullptr && *g.dev.last(0x0D) == bytes({0x0D, 0x07, 0xF4, 0x01, 0xE8, 0x03}),
        "heartbeat 500/1000");
  g.settle(n.startGuarding(200ms, 3));
  check(t, g.dev.last(0x0C) != nullptr && *g.dev.last(0x0C) == bytes({0x0C, 0x07, 0xC8, 0x00, 0x03}), "guarding 200 × 3");
  g.settle(n.setResponseTiming(10ms, 300ms));
  check(t, g.dev.last(0x2A) != nullptr && *g.dev.last(0x2A) == bytes({0x2A, 0x07, 0x0A, 0x00, 0x2C, 0x01}),
        "delay 10, timeout 300");
}

// --- SDO -------------------------------------------------------------------

void sdoWriteFrameAndLimit(TestContext &t) {
  Rig g;
  g.start();
  Bytes data = bytes({0xDE, 0xAD, 0xBE, 0xEF});
  Request r = g.settle(g.master.node(NodeId{5}).sdo(0x1010, 3).write(DataView(data)));
  check(t, r.ok(), "успех");
  check(t,
        g.dev.last(0x11) != nullptr &&
            *g.dev.last(0x11) == bytes({0x11, 0x05, 0x10, 0x10, 0x03, 0x04, 0x00, 0xDE, 0xAD, 0xBE, 0xEF}),
        "кадр записи");
  Bytes big;
  for (std::size_t i = 0; i < 249; i++) {
    big.push_back(0);
  }
  Request tooBig = g.master.node(NodeId{5}).sdo(0x1010, 3).write(DataView(big));
  check(t, tooBig.ready(), "сразу готов");
  checkEq<int>(t, e(tooBig.error()), e(Error::LimitExceeded), "249 байт — LimitExceeded");
}

void sdoAbortFrame(TestContext &t) {
  Rig g;
  g.start();
  Request r = g.settle(g.master.node(NodeId{5}).sdo(0x1010, 3).abort(0x06020000));
  check(t, r.ok(), "успех");
  check(t, g.dev.last(0x12) != nullptr && *g.dev.last(0x12) == bytes({0x12, 0x05, 0x10, 0x10, 0x03, 0x00, 0x00, 0x02, 0x06}),
        "кадр abort");
}

void sdoReadExpeditedAndAbort(TestContext &t) {
  Rig g;
  g.start();
  Bytes reply = bytes({0x10, 0x05, 0xFF, 0x4F, 0x17, 0x10, 0x00, 0xF4, 0x01});
  g.dev.on(0x10, &replyBytes, &reply);
  SdoData out;
  out.push_back(0xEE);
  Request r = g.take(g.master.node(NodeId{5}).sdo(0x1017, 0).read(), out);
  check(t, r.ok(), "успех");
  check(t, out == bytes({0xF4, 0x01}), "данные объекта");

  Bytes abort = bytes({0x10, 0x05, 0x80, 0x80, 0x17, 0x10, 0x00, 0x00, 0x00, 0x09, 0x06});
  g.dev.on(0x10, &replyBytes, &abort);
  SdoData out2;
  out2.push_back(0xEE);
  Request ab = g.take(g.master.node(NodeId{5}).sdo(0x1017, 0).read(), out2);
  checkEq<int>(t, e(ab.error()), e(Error::Aborted), "Aborted");
  check(t, out2 == bytes({0xEE}), "out не тронут: запрос не успешен");
}

struct SegSource {
  std::uint32_t total = 0;
  std::size_t offset = 0;
  FixedArray<std::uint8_t, 4096> expected;
};

void emitNextSegment(FakePort &port, DataView, void *ctx) {
  SegSource &s = *static_cast<SegSource *>(ctx);
  if (s.offset < s.total) {
    Bytes p = bytes({0x10, 0x05, 0xFF, static_cast<std::uint8_t>(s.offset == 0 ? 0x41 : 0x00), 0x21, 0x00, 0x02});
    cpm::putLe32(p, s.total);
    const std::size_t left = s.total - s.offset;
    const std::size_t n = left < 240 ? left : 240;  // 240 байт данных в сегменте, как у устройства
    for (std::size_t i = 0; i < n; i++) {
      p.push_back(s.expected[s.offset + i]);
    }
    s.offset += n;
    const Bytes reply = frameOf(DataView(p));
    port.feed(DataView(reply));
  }
}

void sdoReadSegmentedThroughMaster(TestContext &t) {
  Rig g;
  g.start();
  SegSource s;
  s.total = 3000;
  for (std::uint32_t i = 0; i < s.total; i++) {
    s.expected.push_back(static_cast<std::uint8_t>(i * 7u));
  }
  g.dev.on(0x10, &emitNextSegment, &s);
  g.dev.onSegNext(&emitNextSegment, &s);
  SdoData out;
  Request r = g.take(g.master.node(NodeId{5}).sdo(0x2100, 2).read(), out);
  check(t, r.ok(), "успех");
  check(t, out == s.expected, "сегменты собраны в out");
}

// --- PDO -------------------------------------------------------------------

void pdoWriteAndFastFrames(TestContext &t) {
  Rig g;
  g.start();
  cpm::Pdo p = g.master.pdo(CobId{0x0205});
  g.settle(p.write(DataView(bytes({1, 2, 3}))));
  check(t, g.dev.last(0x30) != nullptr && *g.dev.last(0x30) == bytes({0x30, 0x05, 0x02, 0x00, 0x03, 0x01, 0x02, 0x03, 0x00}),
        "запись PDO с подтверждением");
  const std::size_t before = g.dev.commands.size();
  check(t, p.writeFast(DataView(bytes({4, 5})), 1), "writeFast записан");
  g.dev.step();
  checkEq<std::size_t>(t, g.dev.commands.size(), before + 1, "команда ушло на одну больше");
  check(t, g.dev.last(0x30) != nullptr && *g.dev.last(0x30) == bytes({0x30, 0x05, 0x02, 0x01, 0x02, 0x04, 0x05, 0x01}),
        "writeFast: offset 1, tail 1");
  check(t, p.remoteFast(), "remoteFast записан");
  g.dev.step();
  check(t, g.dev.last(0x31) != nullptr && *g.dev.last(0x31) == bytes({0x31, 0x05, 0x02, 0x01}), "remoteFast");
}

void pdoReadLastAndRemote(TestContext &t) {
  Rig g;
  g.start();
  cpm::Pdo p = g.master.pdo(CobId{0x0205});
  Bytes last = bytes({0x38, 0x05, 0x02, 0x00, 0x01, 0xAA, 0xBB});
  g.dev.on(0x38, &replyBytes, &last);
  Bytes out;
  Request r = g.take(p.readLast(), out);
  check(t, r.ok(), "успех");
  check(t, out == bytes({0xAA, 0xBB}), "последние данные PDO");

  Bytes remote = bytes({0x31, 0x05, 0x02, 0x00, 0xCC});
  g.dev.on(0x31, &replyBytes, &remote);
  Bytes out2;
  Request rr = g.take(p.remote(), out2);
  check(t, rr.ok(), "успех");
  check(t, out2 == bytes({0xCC}), "ответ на RTR");
  check(t, g.dev.last(0x31) != nullptr && *g.dev.last(0x31) == bytes({0x31, 0x05, 0x02, 0x00}), "кадр RTR");
}

void pdoParamFrames(TestContext &t) {
  Rig g;
  g.start();
  cpm::Pdo p = g.master.pdo(CobId{0x0186});
  g.settle(p.setTxType(0xFE));
  check(t, g.dev.last(0x35) != nullptr && *g.dev.last(0x35) == bytes({0x35, 0x86, 0x01, 0xFE}), "txType");
  g.settle(p.setEventTimer(10ms));
  check(t, g.dev.last(0x36) != nullptr && *g.dev.last(0x36) == bytes({0x36, 0x86, 0x01, 0x0A, 0x00}), "event timer");
  g.settle(p.setInhibitTime(20ms));
  check(t, g.dev.last(0x3A) != nullptr && *g.dev.last(0x3A) == bytes({0x3A, 0x86, 0x01, 0x14, 0x00}), "inhibit time");
  g.settle(p.setUsedEntries(2));
  check(t, g.dev.last(0x34) != nullptr && *g.dev.last(0x34) == bytes({0x34, 0x86, 0x01, 0x02}), "used entries");
  g.settle(p.changeId(CobId{0x0286}));
  check(t, g.dev.last(0x32) != nullptr && *g.dev.last(0x32) == bytes({0x32, 0x86, 0x01, 0x86, 0x02}), "change id");
  check(t, !g.dev.cancels.empty() && g.dev.cancels[g.dev.cancels.size() - 1] == bytes({0x60, 0x32, 0x86, 0x02}),
        "отмена — по новому COB-ID");
}

void pdoInfoDecoded(TestContext &t) {
  Rig g;
  g.start();
  Bytes resp = bytes({0x37, 0x86, 0x01, 0x00, 0x01, 0x00, 0x01, 0xFE, 0x64, 0x00, 0x02});
  cpm::putLe32(resp, 0x60000108);
  cpm::putLe32(resp, 0x60100208);
  g.dev.on(0x37, &replyBytes, &resp);
  PdoMapping m;
  Request r = g.take(g.master.pdo(CobId{0x0186}).info(), m);
  check(t, r.ok(), "успех");
  checkEq<int>(t, m.cobId.value, 0x186, "COB-ID");
  checkEq<int>(t, m.number, 1, "номер");
  checkEq<int>(t, static_cast<int>(m.direction), 1, "направление Tx");
  checkEq<int>(t, m.txType, 0xFE, "тип передачи");
  checkEq<int>(t, m.eventTimer, 100, "event timer");
  checkEq<std::size_t>(t, m.entries.size(), 2, "две записи mapping");
  if (m.entries.size() == 2) {
    checkEq<std::uint32_t>(t, m.entries[0], 0x60000108u, "запись 0");
    checkEq<std::uint32_t>(t, m.entries[1], 0x60100208u, "запись 1");
  }
}

void nodePdoInstallAndEntryFrames(TestContext &t) {
  Rig g;
  g.start();
  PdoMapping m;
  m.cobId = CobId{0x0207};
  m.direction = cpm::PdoDirection::Rx;
  m.number = 1;
  m.txType = 0xFF;
  m.entries.push_back(0x60000108);
  m.entries.push_back(0x60100208);
  g.settle(g.master.node(NodeId{7}).installPdo(m));
  check(
      t,
      g.dev.last(0x1C) != nullptr && *g.dev.last(0x1C) == bytes({0x1C, 0x07, 0x07, 0x02, 0x00, 0x01, 0x00, 0xFF, 0x00, 0x00,
                                                                 0x02, 0x08, 0x01, 0x00, 0x60, 0x08, 0x02, 0x10, 0x60}),
      "InstallPdoList");
  g.settle(g.master.node(NodeId{7}).removePdo(CobId{0x0207}, 0));
  check(t, g.dev.last(0x1D) != nullptr && *g.dev.last(0x1D) == bytes({0x1D, 0x07, 0x07, 0x02, 0x00}), "RemovePdoList");
  g.settle(g.master.node(NodeId{7}).definePdoEntry(CobId{0x0386}, cpm::PdoDirection::Tx, 1, 0x60000101));
  const bool dynamicOk = g.dev.last(0x33) != nullptr &&
                         *g.dev.last(0x33) == bytes({0x33, 0x07, 0x86, 0x03, 0x01, 0x01, 0x01, 0x01, 0x00, 0x60});
  if (!dynamicOk) {
    dump("dynamic pdo", g.dev);
  }
  check(t, dynamicOk, "DynamicPDO");
  check(t, !g.dev.cancels.empty() && g.dev.cancels[g.dev.cancels.size() - 1] == bytes({0x60, 0x33, 0x86, 0x03}),
        "отмена DynamicPDO по COB-ID");

  // Сверх ёмкости entries тип не позволит; проверяем границу — ровно kMaxPdoEntries проходит.
  PdoMapping big;
  for (std::size_t i = 0; i < cpm::kMaxPdoEntries; i++) {
    big.entries.push_back(static_cast<std::uint32_t>(i));
  }
  Request lim = g.master.node(NodeId{7}).installPdo(big);
  check(t, !lim.ready(), "61 запись — запрос отправлен");
  lim.release();
}

void nodeSyncEmcyFrames(TestContext &t) {
  Rig g;
  g.start();
  cpm::Node n = g.master.node(NodeId{7});
  g.settle(n.listSyncId(CobId{0x80}));
  check(t, g.dev.last(0x1E) != nullptr && *g.dev.last(0x1E) == bytes({0x1E, 0x07, 0x80, 0x00}), "SYNC list");
  g.settle(n.setSyncId(CobId{0x81}));
  check(t, g.dev.last(0x17) != nullptr && *g.dev.last(0x17) == bytes({0x17, 0x07, 0x81, 0x00}), "SYNC id");
  Bytes sid = bytes({0x19, 0x07, 0x00, 0x80, 0x00});
  g.dev.on(0x19, &replyBytes, &sid);
  CobId got{0};
  Request sync = g.settle(n.syncId());
  check(t, sync.ok() && sync.get(got), "успех");
  checkEq<int>(t, got.value, 0x80, "SYNC COB-ID");
  g.settle(n.listEmcyId(CobId{0x87}));
  check(t, g.dev.last(0x1F) != nullptr && *g.dev.last(0x1F) == bytes({0x1F, 0x07, 0x87, 0x00}), "EMCY list");
  Bytes emcy = bytes({0x1B, 0x07, 0x00, 0x01, 1, 2, 3, 4, 5, 6, 7, 8});
  g.dev.on(0x1B, &replyBytes, &emcy);
  cpm::EmcyEvent last;
  Request emcyRead = g.settle(n.lastEmcy());
  check(t, emcyRead.ok() && emcyRead.get(last), "успех");
  checkEq<int>(t, last.node.value, 7, "узел");
  check(t, DataView(last.data) == DataView(bytes({1, 2, 3, 4, 5, 6, 7, 8})), "данные EMCY");
}

void nodePdoIdsDecoded(TestContext &t) {
  Rig g;
  g.start();
  Bytes reply = bytes({0x15, 0x07, 0x00, 0x07, 0x02, 0x09, 0x02});
  g.dev.on(0x15, &replyBytes, &reply);
  FixedArray<CobId, cpm::kMaxPdoIds> ids;
  Request idsRead = g.settle(g.master.node(NodeId{7}).pdoIds(cpm::PdoDirection::Rx));
  check(t, idsRead.ok() && idsRead.get(ids), "успех");
  checkEq<std::size_t>(t, ids.size(), 2, "два COB-ID");
  if (ids.size() == 2) {
    checkEq<int>(t, ids[0].value, 0x207, "0x207");
    checkEq<int>(t, ids[1].value, 0x209, "0x209");
  }
}

// --- EDS: настройка узла ----------------------------------------------------

void edsConfigureSendsFullSequence(TestContext &t) {
  Rig g;
  g.start();
  EdsFile eds;
  check(t, parseEds(kEds, eds, NodeId{7}), "EDS разобран");
  Request job = g.master.configureFromEds(NodeId{7}, eds, 50ms, 300ms);
  check(t, job.slot != nullptr, "цепочка запущена");
  if (job.slot != nullptr) {
    check(t, !job.ready(), "цепочка в работе");
    std::size_t turns = 0;
    while (!job.ready() && turns < 100) {
      g.spin();
      turns++;
    }
    check(t, job.ready(), "цепочка завершена");
    check(t, job.ok(), "успех");

    // Цепочка: AddNode, NMT Start, SYNC, EMCY, RPDO, TPDO
    FixedArray<std::uint8_t, 16> classes;
    for (std::size_t i = 0; i < g.dev.commands.size(); i++) {
      classes.push_back(g.dev.commands[i].empty() ? 0 : g.dev.commands[i][0]);
    }
    // 0x02 — InitMaster от start()
    const Bytes expected = bytes({0x02, 0x0A, 0x0E, 0x1E, 0x1F, 0x1C, 0x1C});
    if (!(classes == expected)) {
      dump("eds sequence", g.dev);
    }
    check(t, classes == expected, "последовательность команд");
    if (g.dev.commands.size() == expected.size()) {
      check(t, g.dev.commands[1] == bytes({0x0A, 0x07, 0x02, 0x32, 0x00, 0x2C, 0x01}), "AddNode");
      check(t, g.dev.commands[2] == bytes({0x0E, 0x07, 0x01}), "NMT Start");
      check(t, g.dev.commands[3] == bytes({0x1E, 0x07, 0x80, 0x00}), "SYNC list");
      check(t, g.dev.commands[4] == bytes({0x1F, 0x07, 0x87, 0x00}), "EMCY list: 0x80 + node 7");
      // RPDO: cob 0x207 ($NODEID+0x200), Rx, no 1, txType 255, timer 0, 2 записи
      check(t,
            g.dev.commands[5] == bytes({0x1C, 0x07, 0x07, 0x02, 0x00, 0x01, 0x00, 0xFF, 0x00, 0x00, 0x02, 0x08, 0x01, 0x00,
                                        0x60, 0x08, 0x02, 0x10, 0x60}),
            "RPDO");
      // TPDO: cob 0x187, Tx, no 1, txType 254, event timer 100, 1 запись
      check(t,
            g.dev.commands[6] ==
                bytes({0x1C, 0x07, 0x87, 0x01, 0x01, 0x01, 0x00, 0xFE, 0x64, 0x00, 0x01, 0x10, 0x00, 0x00, 0x20}),
            "TPDO");
    }
    checkEq<std::size_t>(t, g.link.pendingCount(), 0, "ничего в полёте");
    job.release();
  }
}

void edsConfigureFailsOnStepError(TestContext &t) {
  Rig g;
  g.start();
  g.dev.setStatus(0x0E, 9);  // NMT Start отвечает ошибкой
  EdsFile eds;
  static_cast<void>(parseEds(kEds, eds, NodeId{7}));
  Request job = g.master.configureFromEds(NodeId{7}, eds);
  check(t, job.slot != nullptr, "цепочка запущена");
  if (job.slot != nullptr) {
    g.settle(job, 100);
    check(t, job.ready(), "цепочка завершена");
    check(t, !job.ok(), "не успех");
    checkEq<int>(t, job.status(), 9, "статус устройства");
    checkEq<int>(t, e(job.error()), e(Error::None), "слово устройства, не библиотека");
    checkEq<std::size_t>(t, g.link.pendingCount(), 0, "ничего в полёте");
    job.release();
  }
}

void edsConfigureRequiresValidFileAndSingleJob(TestContext &t) {
  Rig g;
  g.start();
  EdsFile empty;
  check(t, g.master.configureFromEds(NodeId{7}, empty).slot == nullptr, "пустой EDS не принимается");
  checkEq<int>(t, e(g.master.error()), e(Error::InvalidArgument), "InvalidArgument");

  EdsFile noProfile;
  static_cast<void>(parseEds("[1017]\nDefaultValue=500\n", noProfile, NodeId{7}));
  Request job = g.master.configureFromEds(NodeId{7}, noProfile);
  check(t, job.slot != nullptr, "цепочка запущена");
  if (job.slot != nullptr) {
    g.settle(job, 100);
    check(t, job.ready(), "цепочка завершена");
    check(t, !job.ok(), "не успех");
    checkEq<int>(t, e(job.error()), e(Error::InvalidArgument), "нет [1000]");
    job.release();
  }

  EdsFile eds;
  static_cast<void>(parseEds(kEds, eds, NodeId{7}));
  Request a = g.master.configureFromEds(NodeId{7}, eds);
  check(t, a.slot != nullptr, "цепочка запущена");
  check(t, g.master.configureFromEds(NodeId{8}, eds).slot == nullptr, "предыдущая цепочка ещё идёт");
  checkEq<int>(t, e(g.master.error()), e(Error::Busy), "Busy");
  if (a.slot != nullptr) {
    g.settle(a, 100);
    a.release();
  }
}

void edsConfigureTimeoutOfStep(TestContext &t) {
  Rig g;
  g.start();
  EdsFile eds;
  static_cast<void>(parseEds(kEds, eds, NodeId{7}));
  Request job = g.master.configureFromEds(NodeId{7}, eds);
  g.dev.answer = false;
  g.spin(1);  // AddNode отправлен
  g.clock.ms += 1000;
  if (job.slot != nullptr) {
    g.settle(job, 5);
    check(t, job.ready(), "цепочка завершена");
    checkEq<int>(t, e(job.error()), e(Error::Timeout), "Timeout");
    job.release();
  }
}

const TestCase kCases[] = {
    {"master_start_handshake_and_init", &masterStartHandshakeAndInit},
    {"master_start_writes_handshake_then_init", &masterStartWritesHandshakeThenInit},
    {"master_start_handshake_fails_when_device_silent", &masterStartHandshakeFailsWhenDeviceSilent},
    {"master_start_rejects_invalid_node", &masterStartRejectsInvalidNode},
    {"master_not_started_rejects_commands", &masterNotStartedRejectsCommands},
    {"master_shutdown", &masterShutdown},
    {"master_add_node_frame", &masterAddNodeFrame},
    {"master_firmware_version_decoded", &masterFirmwareVersionDecoded},
    {"master_scan_decodes_bitmask", &masterScanDecodesBitmask},
    {"master_can_status_frame_has_zero_id", &masterCanStatusFrameHasZeroId},
    {"master_listen_only_frame", &masterListenOnlyFrame},
    {"master_poll_due_in", &masterPollDueIn},
    {"master_sync_and_polling_frames", &masterSyncAndPollingFrames},
    {"master_read_pdos_decodes", &masterReadPdosDecodes},
    {"master_events_reach_sink", &masterEventsReachSink},
    {"node_nmt_frames_and_state", &nodeNmtFramesAndState},
    {"node_status_from_events", &nodeStatusFromEvents},
    {"node_status_from_requests", &nodeStatusFromRequests},
    {"node_heartbeat_and_guarding_frames", &nodeHeartbeatAndGuardingFrames},
    {"sdo_write_frame_and_limit", &sdoWriteFrameAndLimit},
    {"sdo_abort_frame", &sdoAbortFrame},
    {"sdo_read_expedited_and_abort", &sdoReadExpeditedAndAbort},
    {"sdo_read_segmented_through_master", &sdoReadSegmentedThroughMaster},
    {"pdo_write_and_fast_frames", &pdoWriteAndFastFrames},
    {"pdo_read_last_and_remote", &pdoReadLastAndRemote},
    {"pdo_param_frames", &pdoParamFrames},
    {"pdo_info_decoded", &pdoInfoDecoded},
    {"node_pdo_install_and_entry_frames", &nodePdoInstallAndEntryFrames},
    {"node_sync_emcy_frames", &nodeSyncEmcyFrames},
    {"node_pdo_ids_decoded", &nodePdoIdsDecoded},
    {"eds_configure_sends_full_sequence", &edsConfigureSendsFullSequence},
    {"eds_configure_fails_on_step_error", &edsConfigureFailsOnStepError},
    {"eds_configure_requires_valid_file_and_single_job", &edsConfigureRequiresValidFileAndSingleJob},
    {"eds_configure_timeout_of_step", &edsConfigureTimeoutOfStep},
};

}  // namespace

namespace cpm {
namespace test {
TestSuite masterSuite() {
  return TestSuite{kCases, sizeof(kCases) / sizeof(kCases[0])};
}
}  // namespace test
}  // namespace cpm
