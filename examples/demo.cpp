//=========================================================================//
// ПРИМЕР: полный цикл обмена с I-7565-CPM на виртуальном устройстве         //
//=========================================================================//
// Показывает типичную последовательность без железа: start -> addNode ->
// NMT -> SDO -> PDO -> shutdown. Для реального устройства замените FakePort
// на cpm::ComPort и FakeClock на cpm::SteadyClock — остальное без изменений.

#include <cstdio>

#include "cpm/Master.hpp"

#include "../test_support/FakePort.hpp"

using cpm::Bytes;
using cpm::CobId;
using cpm::DataView;
using cpm::Event;
using cpm::EventKind;
using cpm::Link;
using cpm::Master;
using cpm::NodeId;
using cpm::Request;
using cpm::SdoData;
using cpm::test::FakeClock;
using cpm::test::FakeDevice;
using cpm::test::FakePort;
using namespace cpm::test;
using namespace std::chrono_literals;

namespace {

void deviceStep(void *ctx) {
  static_cast<FakeDevice *>(ctx)->step();
}

// События устройства: печать в консоль.
void printEvent(const Event &e, void *) {
  switch (e.kind) {
    case EventKind::BootUp:
      std::printf("событие: boot-up узла %u\n", static_cast<unsigned>(e.node.value));
      break;
    case EventKind::Emcy:
      std::printf("событие: EMCY от узла %u, код %02X%02X\n", static_cast<unsigned>(e.node.value),
                  static_cast<unsigned>(e.data[1]), static_cast<unsigned>(e.data[0]));
      break;
    case EventKind::NmtError:
      std::printf("событие: NMT-ошибка узла %u (режим %u)\n", static_cast<unsigned>(e.node.value),
                  static_cast<unsigned>(e.mode));
      break;
    default:
      break;  // slave-режим мастера в примере не используется
  }
}

// Крутить обмен, пока запрос не завершится; false — ошибка (печатается).
bool wait(Master &m, FakeDevice &dev, FakeClock &clock, Request &r, const char *what) {
  std::size_t guard = 0;
  while (!r.ready() && guard < 500) {
    m.poll();
    dev.step();
    clock.ms++;
    guard++;
  }
  const bool ok = r.ok();
  if (!ok) {
    std::printf("  %-22s -> %s (status %u)\n", what, cpm::toString(r.error()), static_cast<unsigned>(r.status()));
  }
  return ok;
}

// wait() + release().
bool settle(Master &m, FakeDevice &dev, FakeClock &clock, Request &r, const char *what) {
  const bool ok = wait(m, dev, clock, r, what);
  r.release();
  return ok;
}

// wait() + разбор ответа в out + release().
template <typename T>
bool take(Master &m, FakeDevice &dev, FakeClock &clock, Request &r, T &out, const char *what) {
  const bool ok = wait(m, dev, clock, r, what) && r.get(out);
  r.release();
  return ok;
}

void hex(DataView b) {
  for (std::size_t i = 0; i < b.size(); i++) {
    std::printf(" %02X", static_cast<unsigned>(b[i]));
  }
}

}  // namespace

int main() {
  FakePort port;
  FakeClock clock;
  FakeDevice dev{port};
  Link link{port, clock};
  Master master{link};
  port.openFlag = true;
  clock.onSleep = &deviceStep;
  clock.ctx = &dev;

  // Устройство: SDO 0x1017 (heartbeat) = 500 мс, TPDO 0x187 = 4 байта.
  Bytes sdoReply = bytes({0x10, 0x07, 0xFF, 0x4B, 0x17, 0x10, 0x00, 0xF4, 0x01, 0x00});
  Bytes pdoReply = bytes({0x38, 0x87, 0x01, 0x00, 0x01, 0x11, 0x22, 0x33, 0x44});
  dev.on(0x10, &replyBytes, &sdoReply);
  dev.on(0x38, &replyBytes, &pdoReply);

  master.setEventSink(&printEvent, nullptr);

  std::printf("== start\n");
  Request *start = master.start(NodeId{0}, cpm::BaudRate::k125k);
  if (start == nullptr) {
    std::printf("рукопожатие не прошло: %s\n", cpm::toString(master.error()));
    return 1;
  }
  settle(master, dev, clock, *start, "start");

  const NodeId node{7};
  settle(master, dev, clock, master.addNode(node, 0ms, 300ms), "addNode");
  settle(master, dev, clock, master.node(node).nmt(cpm::NmtCommand::Start), "nmt Start");

  SdoData heartbeat;
  take(master, dev, clock, master.node(node).sdo(0x1017, 0).read(), heartbeat, "sdo read 0x1017");
  std::printf("heartbeat =");
  hex(DataView(heartbeat));
  std::printf("\n");

  settle(master, dev, clock, master.node(node).startHeartbeat(500ms, 1500ms), "start heartbeat");

  Bytes pdo;
  take(master, dev, clock, master.pdo(CobId{0x187}).readLast(), pdo, "pdo 0x187 readLast");
  std::printf("pdo 0x187 =");
  hex(DataView(pdo));
  std::printf("\n");

  Bytes data = bytes({1, 2, 3, 4});
  settle(master, dev, clock, master.pdo(CobId{0x205}).write(DataView(data)), "pdo 0x205 write");

  std::printf("== shutdown\n");
  master.shutdown();
  std::printf("команд устройству: %u, отмен: %u, keep-alive: %u\n", static_cast<unsigned>(dev.commands.size()),
              static_cast<unsigned>(dev.cancels.size()), static_cast<unsigned>(dev.raw.size()));
  return 0;
}
