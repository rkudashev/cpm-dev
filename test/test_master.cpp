//=========================================================================//
// ТЕСТЫ: Master, Node, Pdo, SdoObject — кадры, декодирование, EDS-цепочка   //
//=========================================================================//

#include "cpm/Master.hpp"

#include <array>
#include <cstdio>
#include <variant>
#include <fstream>
#include <string>

#include "FakePort.hpp"
#include "test_framework.hpp"

using cpm::Bytes;
using cpm::Cmd;
using cpm::CobId;
using cpm::Error;
using cpm::Event;
using cpm::Link;
using cpm::Master;
using cpm::NmtState;
using cpm::NodeId;
using cpm::PdoMapping;
using cpm::Request;
using namespace cpm::test;

namespace {

int e(Error err) {
  return static_cast<int>(err);
}

using namespace std::chrono_literals;

// Печать полезных нагрузок команд (для разбора провалов сравнения).
void dump(const char *what, const std::vector<Bytes> &cmds) {
  std::printf("  %s (%u):", what, static_cast<unsigned>(cmds.size()));
  for (const auto &c : cmds) {
    std::printf(" |");
    for (const uint8_t b : c)
      std::printf(" %02X", b);
  }
  std::printf("\n");
}

struct Rig {
  FakePort port;
  FakeClock clock;
  FakeDevice dev{port};
  Link link{port, clock};
  Master master{link};

  Rig() {
    port.openFlag = true;
    clock.onSleep = [this] { dev.step(); };
  }

  bool start(NodeId self = NodeId{0}) {
    Request *r = master.start(self, cpm::BaudRate::k125k);
    if (r == nullptr)
      return false;
    settle(*r);
    return master.started();
  }

  void spin(size_t n = 1) {
    for (size_t i = 0; i < n; i++) {
      master.poll();
      dev.step();
      clock.ms++;
    }
  }

  Request &settle(Request &r, size_t max = 200) {
    while (!r.ready() && max-- > 0)
      spin();
    return r;
  }
};

const std::string kEds =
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

}  // namespace

// --- start / shutdown ------------------------------------------------------

TEST(master_start_handshake_and_init) {
  Rig g;
  CHECK(!g.master.started());
  CHECK(g.start(NodeId{5}));
  CHECK(g.master.started());
  CHECK_EQ(g.master.nodeId().value, 5);
  CHECK_EQ(g.dev.handshakes, 1);
  const Bytes *init = g.dev.last(0x02);
  CHECK(init != nullptr);
  CHECK(*init == (Bytes{0x02, 0x05, 0x03}));  // node 5, 125k
  CHECK(g.link.keepAliveEnabled());
}

TEST(master_start_writes_handshake_then_init) {
  FakePort port;
  FakeClock clock;
  Link link{port, clock};
  Master m{link};
  port.openFlag = true;
  clock.onSleep = [&] {
    if (!port.writes.empty() && port.writes.front().size() == 5)
      port.feed(Bytes{'!', '0', '0', '7', '5', '6', '5', 'C', 'P', 'M', '\r', '\n'});
    port.writes.clear();
  };
  CHECK(m.start(NodeId{0}, cpm::BaudRate::k1000k) != nullptr);
  CHECK_EQ(port.writes.size(), 2u);                                // InitMaster и кадр отмены
  CHECK(port.writes[0] == (Bytes{0x3A, 0x03, 0x02, 0x00, 0x07}));  // node 0, 1000k
  CHECK(port.writes[1] == (Bytes{0x3A, 0x03, 0x60, 0x02, 0x00}));
}

TEST(master_start_handshake_fails_when_device_silent) {
  Rig g;
  g.clock.onSleep = nullptr;  // на рукопожатие никто не отвечает
  Request *r = g.master.start(NodeId{0}, cpm::BaudRate::k125k);
  CHECK(r == nullptr);
  CHECK_EQ(e(g.master.error()), e(Error::HandshakeFailed));
  CHECK(!g.master.started());
}

TEST(master_start_rejects_invalid_node) {
  Rig g;
  Request *r = g.master.start(NodeId{200}, cpm::BaudRate::k125k);
  CHECK(r == nullptr);
  CHECK_EQ(e(g.master.error()), e(Error::InvalidArgument));
}

TEST(master_not_started_rejects_commands) {
  Rig g;
  Request &r = g.master.addNode(NodeId{5});
  CHECK(r.ready());
  CHECK_EQ(e(r.error()), e(Error::NotStarted));
}

TEST(master_shutdown) {
  Rig g;
  g.start();
  g.dev.answer = false;
  Request &pending = g.master.node(NodeId{5}).nmt(cpm::NmtCommand::Start);
  (void)pending;
  g.master.shutdown();
  CHECK(!g.master.started());
  CHECK(!g.link.keepAliveEnabled());
  CHECK(pending.ready());
  CHECK_EQ(e(pending.error()), e(Error::Cancelled));
  g.dev.step();
  bool sawShutdown = false;
  for (const auto &p : g.dev.raw)
    sawShutdown = sawShutdown || p == Bytes{0x03};
  CHECK(sawShutdown);
}

// --- узлы, мастер ----------------------------------------------------------

TEST(master_add_node_frame) {
  Rig g;
  g.start();
  Request &r = g.settle(g.master.addNode(NodeId{7}, 50ms, 300ms));
  CHECK(r.ok());
  const Bytes *cmd = g.dev.last(0x0A);
  CHECK(cmd != nullptr);
  CHECK(*cmd == (Bytes{0x0A, 0x07, 0x02, 0x32, 0x00, 0x2C, 0x01}));  // mode 2, delay 50, timeout 300
}

TEST(master_firmware_version_decoded) {
  Rig g;
  g.start();
  g.dev.on(0x05, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x05, 0x00, 0x00, 0x01, 0x02}}; });
  uint16_t v = 0;
  Request &r = g.settle(g.master.firmwareVersion(v));
  CHECK(r.ok());
  CHECK_EQ(v, 0x0201);
}

TEST(master_scan_decodes_bitmask) {
  Rig g;
  g.start();
  Bytes mask(16, 0);
  mask[0] = 0x02;  // узел 2
  mask[1] = 0x80;  // узел 16
  mask[8] = 0x01;  // узел 65
  g.dev.on(0x08, [&](const Bytes &) {
    Bytes p{0x08, 0x00, 0x00};
    p.insert(p.end(), mask.begin(), mask.end());
    return std::vector<Bytes>{p};
  });
  std::vector<NodeId> out;
  Request &r = g.settle(g.master.scan(out));
  CHECK(r.ok());
  CHECK_EQ(out.size(), 3u);
  if (out.size() == 3) {
    CHECK_EQ(out[0].value, 2);
    CHECK_EQ(out[1].value, 16);
    CHECK_EQ(out[2].value, 65);
  }
  const Bytes *cmd = g.dev.last(0x08);
  CHECK(cmd != nullptr);
  CHECK(*cmd == (Bytes{0x08, 0x00, 0x00}));
}

TEST(master_can_status_frame_has_zero_id) {
  Rig g;
  g.start();
  g.dev.on(0x27, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x27, 0x00, 0x00, 0x00, 0x07, 0x00}}; });
  uint8_t st = 0xFF;
  Request &r = g.settle(g.master.canStatus(st));
  CHECK(r.ok());
  CHECK_EQ(st, 0x00);
  CHECK(*g.dev.last(0x27) == (Bytes{0x27, 0x00}));
}

TEST(master_listen_only_frame) {
  Rig g;
  g.start();
  Request &r = g.settle(g.master.setListenOnly(true));
  CHECK(r.ok());
  CHECK(*g.dev.last(0x06) == (Bytes{0x06, 0x01}));
}

TEST(master_sync_and_polling_frames) {
  Rig g;
  g.start();
  g.settle(g.master.sendSync(CobId{0x80}, 100ms, 5));
  CHECK(*g.dev.last(0x39) == (Bytes{0x39, 0x80, 0x00, 0x64, 0x00, 0x05, 0x00, 0x00, 0x00}));
  g.settle(g.master.setPdoRemotePolling({CobId{0x185}, CobId{0x205}}, 20ms));
  CHECK(*g.dev.last(0x23) == (Bytes{0x23, 0x02, 0x85, 0x01, 0x05, 0x02, 0x14, 0x00}));

  Request &bad = g.master.setPdoRemotePolling({}, 20ms);
  CHECK(bad.ready());
  CHECK_EQ(e(bad.error()), e(Error::InvalidArgument));
  std::vector<CobId> tooMany(126);
  Request &bad2 = g.master.setPdoRemotePolling(tooMany, 20ms);
  CHECK_EQ(e(bad2.error()), e(Error::InvalidArgument));
}

TEST(master_read_pdos_decodes) {
  Rig g;
  g.start();
  // Ответ: [n][IsNew n][DLen n][данные]
  g.dev.on(0x24, [](const Bytes &) {
    return std::vector<Bytes>{Bytes{0x24, 0x00, 0x00, 0x02, 0x01, 0x00, 0x02, 0x01, 0xAA, 0xBB, 0xCC}};
  });
  std::vector<cpm::PdoData> out;
  Request &r = g.settle(g.master.readPdos({CobId{0x185}, CobId{0x205}}, out));
  CHECK(r.ok());
  CHECK_EQ(out.size(), 2u);
  if (out.size() == 2) {
    CHECK_EQ(out[0].cobId.value, 0x185);
    CHECK_EQ(out[0].isNew, 1);
    CHECK(out[0].data == (Bytes{0xAA, 0xBB}));
    CHECK_EQ(out[1].cobId.value, 0x205);
    CHECK_EQ(out[1].isNew, 0);
    CHECK(out[1].data == (Bytes{0xCC}));
  }
  CHECK(*g.dev.last(0x24) == (Bytes{0x24, 0x02, 0x85, 0x01, 0x05, 0x02}));
}

TEST(master_events_reach_sink) {
  Rig g;
  g.start();
  std::vector<Event> events;
  g.master.setEventSink([&](const Event &ev) { events.push_back(ev); });
  g.port.feed(frame(Bytes{0x40, 0x00, 0x00, 0x40, 0x09}));
  CHECK_EQ(g.master.poll(), 1u);
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(std::get<cpm::BootUpEvent>(events[0]).node.value, 9);
}

// --- NMT -------------------------------------------------------------------

TEST(node_nmt_frames_and_state) {
  Rig g;
  g.start();
  cpm::Node n = g.master.node(NodeId{7});
  g.settle(n.nmt(cpm::NmtCommand::ResetNode));
  CHECK(*g.dev.last(0x0E) == (Bytes{0x0E, 0x07, 0x81}));
  g.dev.on(0x0F, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x0F, 0x07, 0x00, 5}}; });
  NmtState st = NmtState::Unknown;
  Request &r = g.settle(n.nmtState(st));
  CHECK(r.ok());
  CHECK_EQ(static_cast<int>(st), static_cast<int>(NmtState::Operational));
}

TEST(node_heartbeat_and_guarding_frames) {
  Rig g;
  g.start();
  cpm::Node n = g.master.node(NodeId{7});
  g.settle(n.startHeartbeat(500ms, 1000ms));
  CHECK(*g.dev.last(0x0D) == (Bytes{0x0D, 0x07, 0xF4, 0x01, 0xE8, 0x03}));
  g.settle(n.startGuarding(200ms, 3));
  CHECK(*g.dev.last(0x0C) == (Bytes{0x0C, 0x07, 0xC8, 0x00, 0x03}));
  g.settle(n.setResponseTiming(10ms, 300ms));
  CHECK(*g.dev.last(0x2A) == (Bytes{0x2A, 0x07, 0x0A, 0x00, 0x2C, 0x01}));
}

// --- SDO -------------------------------------------------------------------

TEST(sdo_write_frame_and_limit) {
  Rig g;
  g.start();
  Bytes data{0xDE, 0xAD, 0xBE, 0xEF};
  Request &r = g.settle(g.master.node(NodeId{5}).sdo(0x1010, 3).write(data));
  CHECK(r.ok());
  CHECK(*g.dev.last(0x11) == (Bytes{0x11, 0x05, 0x10, 0x10, 0x03, 0x04, 0x00, 0xDE, 0xAD, 0xBE, 0xEF}));
  Request &big = g.master.node(NodeId{5}).sdo(0x1010, 3).write(Bytes(249));
  CHECK(big.ready());
  CHECK_EQ(e(big.error()), e(Error::LimitExceeded));
}

TEST(sdo_abort_frame) {
  Rig g;
  g.start();
  Request &r = g.settle(g.master.node(NodeId{5}).sdo(0x1010, 3).abort(0x06020000));
  CHECK(r.ok());
  CHECK(*g.dev.last(0x12) == (Bytes{0x12, 0x05, 0x10, 0x10, 0x03, 0x00, 0x00, 0x02, 0x06}));
}

TEST(sdo_read_expedited_and_abort) {
  Rig g;
  g.start();
  g.dev.on(0x10, [](const Bytes &) {
    return std::vector<Bytes>{Bytes{0x10, 0x05, 0xFF, 0x4F, 0x17, 0x10, 0x00, 0xF4, 0x01}};
  });
  Bytes out{0xEE};
  Request &r = g.settle(g.master.node(NodeId{5}).sdo(0x1017, 0).read(out));
  CHECK(r.ok());
  CHECK(out == (Bytes{0xF4, 0x01}));

  g.dev.on(0x10, [](const Bytes &) {
    return std::vector<Bytes>{Bytes{0x10, 0x05, 0x80, 0x80, 0x17, 0x10, 0x00, 0x00, 0x00, 0x09, 0x06}};
  });
  Bytes out2{0xEE};
  Request &ab = g.settle(g.master.node(NodeId{5}).sdo(0x1017, 0).read(out2));
  CHECK_EQ(e(ab.error()), e(Error::Aborted));
  CHECK(out2 == (Bytes{0xEE}));  // out не тронут: запрос не успешен
}

TEST(sdo_read_segmented_through_master) {
  Rig g;
  g.start();
  const uint32_t total = 3000;
  size_t offset = 0;
  Bytes expected(total);
  for (uint32_t i = 0; i < total; i++)
    expected[i] = static_cast<uint8_t>(i * 7);
  const auto nextSeg = [&]() -> Bytes {
    if (offset >= total)
      return Bytes();
    Bytes p{0x10, 0x05, 0xFF, offset == 0 ? static_cast<uint8_t>('A') : uint8_t{0x00}, 0x21, 0x00, 0x02};
    cpm::putLe32(p, total);
    const size_t n = total - offset < 240 ? total - offset : 240;  // 240 байт данных в сегменте, как у устройства
    p.insert(p.end(), expected.begin() + static_cast<std::ptrdiff_t>(offset),
             expected.begin() + static_cast<std::ptrdiff_t>(offset + n));
    offset += n;
    return p;
  };
  g.dev.on(0x10, [&](const Bytes &) -> std::vector<Bytes> { return {nextSeg()}; });
  g.dev.onSegNext([&](const Bytes &) -> std::vector<Bytes> {
    const Bytes p = nextSeg();
    return p.empty() ? std::vector<Bytes>() : std::vector<Bytes>{p};
  });
  Bytes out;
  Request &r = g.settle(g.master.node(NodeId{5}).sdo(0x2100, 2).read(out));
  CHECK(r.ok());
  CHECK(out == expected);
}

// --- PDO -------------------------------------------------------------------

TEST(pdo_write_and_fast_frames) {
  Rig g;
  g.start();
  cpm::Pdo p = g.master.pdo(CobId{0x0205});
  g.settle(p.write(Bytes{1, 2, 3}));
  CHECK(*g.dev.last(0x30) == (Bytes{0x30, 0x05, 0x02, 0x00, 0x03, 0x01, 0x02, 0x03, 0x00}));
  const size_t before = g.dev.commands.size();
  CHECK(p.writeFast(Bytes{4, 5}, 1));
  g.dev.step();
  CHECK_EQ(g.dev.commands.size(), before + 1);
  CHECK(*g.dev.last(0x30) == (Bytes{0x30, 0x05, 0x02, 0x01, 0x02, 0x04, 0x05, 0x01}));
  CHECK(p.remoteFast());
  g.dev.step();
  CHECK(*g.dev.last(0x31) == (Bytes{0x31, 0x05, 0x02, 0x01}));
}

TEST(pdo_read_last_and_remote) {
  Rig g;
  g.start();
  cpm::Pdo p = g.master.pdo(CobId{0x0205});
  g.dev.on(0x38, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x38, 0x05, 0x02, 0x00, 0x01, 0xAA, 0xBB}}; });
  Bytes out;
  Request &r = g.settle(p.readLast(out));
  CHECK(r.ok());
  CHECK(out == (Bytes{0xAA, 0xBB}));
  g.dev.on(0x31, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x31, 0x05, 0x02, 0x00, 0xCC}}; });
  Bytes out2;
  Request &rr = g.settle(p.remote(out2));
  CHECK(rr.ok());
  CHECK(out2 == (Bytes{0xCC}));
  CHECK(*g.dev.last(0x31) == (Bytes{0x31, 0x05, 0x02, 0x00}));
}

TEST(pdo_param_frames) {
  Rig g;
  g.start();
  cpm::Pdo p = g.master.pdo(CobId{0x0186});
  g.settle(p.setTxType(0xFE));
  CHECK(*g.dev.last(0x35) == (Bytes{0x35, 0x86, 0x01, 0xFE}));
  g.settle(p.setEventTimer(10ms));
  CHECK(*g.dev.last(0x36) == (Bytes{0x36, 0x86, 0x01, 0x0A, 0x00}));
  g.settle(p.setInhibitTime(20ms));
  CHECK(*g.dev.last(0x3A) == (Bytes{0x3A, 0x86, 0x01, 0x14, 0x00}));
  g.settle(p.setUsedEntries(2));
  CHECK(*g.dev.last(0x34) == (Bytes{0x34, 0x86, 0x01, 0x02}));
  g.settle(p.changeId(CobId{0x0286}));
  CHECK(*g.dev.last(0x32) == (Bytes{0x32, 0x86, 0x01, 0x86, 0x02}));
  CHECK(g.dev.cancels.back() == (Bytes{0x60, 0x32, 0x86, 0x02}));  // отмена — по новому COB-ID
}

TEST(pdo_info_decoded) {
  Rig g;
  g.start();
  Bytes resp{0x37, 0x86, 0x01, 0x00, 0x01, 0x00, 0x01, 0xFE, 0x64, 0x00, 0x02};
  cpm::putLe32(resp, 0x60000108);
  cpm::putLe32(resp, 0x60100208);
  g.dev.on(0x37, [&](const Bytes &) { return std::vector<Bytes>{resp}; });
  PdoMapping m;
  Request &r = g.settle(g.master.pdo(CobId{0x0186}).info(m));
  CHECK(r.ok());
  CHECK_EQ(m.cobId.value, 0x186);
  CHECK_EQ(m.number, 1);
  CHECK_EQ(static_cast<int>(m.direction), 1);
  CHECK_EQ(m.txType, 0xFE);
  CHECK_EQ(m.eventTimer, 100);
  CHECK_EQ(m.entries.size(), 2u);
  if (m.entries.size() == 2) {
    CHECK_EQ(m.entries[0], 0x60000108u);
    CHECK_EQ(m.entries[1], 0x60100208u);
  }
}

TEST(node_pdo_install_and_entry_frames) {
  Rig g;
  g.start();
  PdoMapping m;
  m.cobId = CobId{0x0207};
  m.direction = cpm::PdoDirection::Rx;
  m.number = 1;
  m.txType = 0xFF;
  m.entries = {0x60000108, 0x60100208};
  g.settle(g.master.node(NodeId{7}).installPdo(m));
  CHECK(*g.dev.last(0x1C) == (Bytes{0x1C, 0x07, 0x07, 0x02, 0x00, 0x01, 0x00, 0xFF, 0x00, 0x00, 0x02, 0x08, 0x01, 0x00, 0x60,
                                    0x08, 0x02, 0x10, 0x60}));
  g.settle(g.master.node(NodeId{7}).removePdo(CobId{0x0207}, 0));
  CHECK(*g.dev.last(0x1D) == (Bytes{0x1D, 0x07, 0x07, 0x02, 0x00}));
  g.settle(g.master.node(NodeId{7}).definePdoEntry(CobId{0x0386}, cpm::PdoDirection::Tx, 1, 0x60000101));
  if (g.dev.last(0x33) == nullptr ||
      *g.dev.last(0x33) != (Bytes{0x33, 0x07, 0x86, 0x03, 0x01, 0x01, 0x01, 0x01, 0x00, 0x60}))
    dump("dynamic pdo", g.dev.commands);
  CHECK(*g.dev.last(0x33) == (Bytes{0x33, 0x07, 0x86, 0x03, 0x01, 0x01, 0x01, 0x01, 0x00, 0x60}));
  CHECK(g.dev.cancels.back() == (Bytes{0x60, 0x33, 0x86, 0x03}));

  PdoMapping big;
  big.entries.resize(PdoMapping::kMaxEntries + 1);
  Request &lim = g.master.node(NodeId{7}).installPdo(big);
  CHECK_EQ(e(lim.error()), e(Error::LimitExceeded));
}

TEST(node_sync_emcy_frames) {
  Rig g;
  g.start();
  cpm::Node n = g.master.node(NodeId{7});
  g.settle(n.listSyncId(CobId{0x80}));
  CHECK(*g.dev.last(0x1E) == (Bytes{0x1E, 0x07, 0x80, 0x00}));
  g.settle(n.setSyncId(CobId{0x81}));
  CHECK(*g.dev.last(0x17) == (Bytes{0x17, 0x07, 0x81, 0x00}));
  g.dev.on(0x19, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x19, 0x07, 0x00, 0x80, 0x00}}; });
  CobId sid{0};
  CHECK(g.settle(n.syncId(sid)).ok());
  CHECK_EQ(sid.value, 0x80);
  g.settle(n.listEmcyId(CobId{0x87}));
  CHECK(*g.dev.last(0x1F) == (Bytes{0x1F, 0x07, 0x87, 0x00}));
  g.dev.on(0x1B, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x1B, 0x07, 0x00, 0x01, 1, 2, 3, 4, 5, 6, 7, 8}}; });
  cpm::EmcyEvent emcy;
  CHECK(g.settle(n.lastEmcy(emcy)).ok());
  CHECK_EQ(emcy.node.value, 7);
  CHECK(emcy.data == (std::array<uint8_t, 8>{1, 2, 3, 4, 5, 6, 7, 8}));
}

TEST(node_pdo_ids_decoded) {
  Rig g;
  g.start();
  g.dev.on(0x15, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x15, 0x07, 0x00, 0x07, 0x02, 0x09, 0x02}}; });
  std::vector<CobId> ids;
  CHECK(g.settle(g.master.node(NodeId{7}).pdoIds(cpm::PdoDirection::Rx, ids)).ok());
  CHECK_EQ(ids.size(), 2u);
  if (ids.size() == 2) {
    CHECK_EQ(ids[0].value, 0x207);
    CHECK_EQ(ids[1].value, 0x209);
  }
}

// --- EDS: настройка узла ----------------------------------------------------

TEST(eds_configure_sends_full_sequence) {
  Rig g;
  g.start();
  cpm::EdsFile eds = cpm::EdsFile::parse(kEds, NodeId{7});
  Request *job = g.master.configureFromEds(NodeId{7}, eds, 50ms, 300ms);
  CHECK(job != nullptr);
  CHECK(!job->ready());
  size_t turns = 0;
  while (!job->ready() && turns++ < 100)
    g.spin();
  CHECK(job->ready());
  CHECK(job->ok());

  // Цепочка: AddNode, NMT Start, SYNC, EMCY, RPDO, TPDO
  std::vector<uint8_t> classes;
  for (const auto &c : g.dev.commands)
    classes.push_back(c.empty() ? 0 : c[0]);
  const std::vector<uint8_t> expected{0x02, 0x0A, 0x0E, 0x1E, 0x1F, 0x1C, 0x1C};  // 0x02 — InitMaster от start()
  if (classes != expected)
    dump("eds sequence", g.dev.commands);
  CHECK(classes == expected);
  CHECK_EQ(g.dev.commands.size(), expected.size());
  if (g.dev.commands.size() != expected.size())
    return;

  CHECK(g.dev.commands[0 + 1] == (Bytes{0x0A, 0x07, 0x02, 0x32, 0x00, 0x2C, 0x01}));
  CHECK(g.dev.commands[1 + 1] == (Bytes{0x0E, 0x07, 0x01}));
  CHECK(g.dev.commands[2 + 1] == (Bytes{0x1E, 0x07, 0x80, 0x00}));
  CHECK(g.dev.commands[3 + 1] == (Bytes{0x1F, 0x07, 0x87, 0x00}));  // 0x80 + node 7
  // RPDO: cob 0x207 ($NODEID+0x200), Rx, no 1, txType 255, timer 0, 2 записи
  CHECK(g.dev.commands[4 + 1] == (Bytes{0x1C, 0x07, 0x07, 0x02, 0x00, 0x01, 0x00, 0xFF, 0x00, 0x00, 0x02, 0x08, 0x01, 0x00,
                                        0x60, 0x08, 0x02, 0x10, 0x60}));
  // TPDO: cob 0x187, Tx, no 1, txType 254, event timer 100, 1 запись
  CHECK(g.dev.commands[5 + 1] ==
        (Bytes{0x1C, 0x07, 0x87, 0x01, 0x01, 0x01, 0x00, 0xFE, 0x64, 0x00, 0x01, 0x10, 0x00, 0x00, 0x20}));
  CHECK_EQ(g.link.pendingCount(), 0u);
  job->release();
}

TEST(eds_configure_fails_on_step_error) {
  Rig g;
  g.start();
  g.dev.setStatus(0x0E, 9);  // NMT Start отвечает ошибкой
  cpm::EdsFile eds = cpm::EdsFile::parse(kEds, NodeId{7});
  Request *job = g.master.configureFromEds(NodeId{7}, eds);
  size_t turns = 0;
  while (!job->ready() && turns++ < 100)
    g.spin();
  CHECK(job->ready());
  CHECK(!job->ok());
  CHECK_EQ(job->status(), 9);
  CHECK_EQ(e(job->error()), e(Error::None));  // слово устройства
  CHECK_EQ(g.link.pendingCount(), 0u);
}

TEST(eds_configure_requires_valid_file_and_single_job) {
  Rig g;
  g.start();
  cpm::EdsFile empty;
  CHECK(g.master.configureFromEds(NodeId{7}, empty) == nullptr);
  CHECK_EQ(e(g.master.error()), e(Error::InvalidArgument));

  cpm::EdsFile noProfile = cpm::EdsFile::parse("[1017]\nDefaultValue=500\n", NodeId{7});
  Request *job = g.master.configureFromEds(NodeId{7}, noProfile);
  CHECK(job != nullptr);
  size_t turns = 0;
  while (!job->ready() && turns++ < 100)
    g.spin();
  CHECK(job->ready());
  CHECK(!job->ok());
  CHECK_EQ(e(job->error()), e(Error::InvalidArgument));  // нет [1000]

  cpm::EdsFile eds = cpm::EdsFile::parse(kEds, NodeId{7});
  Request *a = g.master.configureFromEds(NodeId{7}, eds);
  CHECK(a != nullptr);
  CHECK(g.master.configureFromEds(NodeId{8}, eds) == nullptr);  // предыдущая цепочка ещё идёт
  CHECK_EQ(e(g.master.error()), e(Error::Busy));
}

TEST(eds_configure_timeout_of_step) {
  Rig g;
  g.start();
  cpm::EdsFile eds = cpm::EdsFile::parse(kEds, NodeId{7});
  Request *job = g.master.configureFromEds(NodeId{7}, eds);
  g.dev.answer = false;
  g.spin(1);  // AddNode отправлен
  size_t turns = 0;
  g.clock.ms += 1000;
  while (!job->ready() && turns++ < 5)
    g.spin();
  CHECK(job->ready());
  CHECK_EQ(e(job->error()), e(Error::Timeout));
}
