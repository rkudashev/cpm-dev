//=========================================================================//
// ПРИМЕР: полный цикл обмена с I-7565-CPM на виртуальном устройстве         //
//=========================================================================//
// Показывает типичную последовательность без железа: start -> addNode ->
// NMT -> SDO -> PDO -> shutdown. Для реального устройства замените FakePort
// на cpm::ComPort и FakeClock на cpm::SteadyClock — остальное без изменений.

#include <cstdio>
#include <string>

#include "cpm/Master.hpp"

#include "../test/FakePort.hpp"

using cpm::Bytes;
using cpm::CobId;
using cpm::NodeId;
using cpm::Request;
using namespace cpm::test;
using namespace std::chrono_literals;

namespace {

// Крутить обмен, пока запрос не завершится.
bool settle(cpm::Master &m, FakeDevice &dev, FakeClock &clock, Request &r, const char *what) {
  size_t guard = 0;
  while (!r.ready() && guard++ < 500) {
    m.poll();
    dev.step();
    clock.ms++;
  }
  const bool ok = r.ok();
  if (!ok)
    std::printf("  %-22s -> %s (status %u)\n", what, cpm::toString(r.error()), r.status());
  r.release();
  return ok;
}

void hex(const Bytes &b) {
  for (const uint8_t x : b)
    std::printf(" %02X", x);
}

}  // namespace

int main() {
  FakePort port;
  FakeClock clock;
  FakeDevice dev{port};
  cpm::Link link{port, clock};
  cpm::Master master{link};
  port.openFlag = true;
  clock.onSleep = [&] { dev.step(); };

  // Устройство: SDO 0x1017 (heartbeat) = 500 мс, TPDO 0x187 = 4 байта.
  dev.on(0x10, [](const Bytes &) {
    return std::vector<Bytes>{Bytes{0x10, 0x07, 0xFF, 0x4B, 0x17, 0x10, 0x00, 0xF4, 0x01, 0x00}};
  });
  dev.on(0x38, [](const Bytes &) {
    return std::vector<Bytes>{Bytes{0x38, 0x87, 0x01, 0x00, 0x01, 0x11, 0x22, 0x33, 0x44}};
  });

  master.setEventSink([](const cpm::Event &ev) {
    if (const auto *e = std::get_if<cpm::BootUpEvent>(&ev))
      std::printf("событие: boot-up узла %u\n", e->node.value);
    else if (const auto *e = std::get_if<cpm::EmcyEvent>(&ev))
      std::printf("событие: EMCY от узла %u, код %02X%02X\n", e->node.value, e->data[1], e->data[0]);
    else if (const auto *e = std::get_if<cpm::NmtErrorEvent>(&ev))
      std::printf("событие: NMT-ошибка узла %u (режим %u)\n", e->node.value, e->mode);
  });

  std::printf("== start\n");
  cpm::Request *start = master.start(NodeId{0}, cpm::BaudRate::k125k);
  if (start == nullptr) {
    std::printf("рукопожатие не прошло: %s\n", cpm::toString(master.error()));
    return 1;
  }
  settle(master, dev, clock, *start, "start");

  const NodeId node{7};
  settle(master, dev, clock, master.addNode(node, 0ms, 300ms), "addNode");
  settle(master, dev, clock, master.node(node).nmt(cpm::NmtCommand::Start), "nmt Start");

  Bytes heartbeat;
  settle(master, dev, clock, master.node(node).sdo(0x1017, 0).read(heartbeat), "sdo read 0x1017");
  std::printf("heartbeat =");
  hex(heartbeat);
  std::printf("\n");

  settle(master, dev, clock, master.node(node).startHeartbeat(500ms, 1500ms), "start heartbeat");

  Bytes pdo;
  settle(master, dev, clock, master.pdo(CobId{0x187}).readLast(pdo), "pdo 0x187 readLast");
  std::printf("pdo 0x187 =");
  hex(pdo);
  std::printf("\n");

  settle(master, dev, clock, master.pdo(CobId{0x205}).write(Bytes{1, 2, 3, 4}), "pdo 0x205 write");

  std::printf("== shutdown\n");
  master.shutdown();
  std::printf("команд устройству: %u, отмен: %u, keep-alive: %u\n", static_cast<unsigned>(dev.commands.size()),
              static_cast<unsigned>(dev.cancels.size()), static_cast<unsigned>(dev.raw.size()));
  return 0;
}
