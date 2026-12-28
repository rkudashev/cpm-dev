//=========================================================================//
// ТЕСТЫ: Link — кадры, сопоставление, таймауты, сегменты, события           //
//=========================================================================//
// Формы кадров сверяются с записями трафика оригинальной DLL
// (I7565CPM_reconstructed/test/test_runs/*/log.dev.log).

#include <array>
#include <variant>

#include "cpm/Link.hpp"

#include "FakePort.hpp"
#include "test_framework.hpp"

using cpm::Bytes;
using cpm::Cmd;
using cpm::Error;
using cpm::Event;
using cpm::IdKind;
using cpm::Link;
using cpm::Request;
using namespace cpm::test;

namespace {

int e(Error err) {
  return static_cast<int>(err);
}

int e(Request::State s) {
  return static_cast<int>(s);
}

// Стойка: порт + время + устройство + канал.
struct Rig {
  FakePort port;
  FakeClock clock;
  FakeDevice dev{port};
  Link link{port, clock};

  Rig() {
    port.openFlag = true;
  }

  // poll() библиотеки, затем ответ устройства, затем +1 мс.
  void spin(size_t n = 1) {
    for (size_t i = 0; i < n; i++) {
      link.poll();
      dev.step();
      clock.ms++;
    }
  }

  // Крутить, пока запрос не готов (не больше max оборотов).
  Request &settle(Request &r, size_t max = 50) {
    while (!r.ready() && max-- > 0)
      spin();
    return r;
  }
};

}  // namespace

// --- исходящие кадры -------------------------------------------------------

TEST(link_send_builds_command_and_cancel_frames) {
  Rig g;
  Request &r = g.link.send(Cmd::SdoRead, IdKind::Node, 5, Bytes{0x00, 0x0A, 0x01});
  CHECK(!r.ready());
  CHECK_EQ(g.link.pendingCount(), 1u);
  g.dev.step();
  const Bytes *cmd = g.dev.last(0x10);
  CHECK(cmd != nullptr);
  CHECK(*cmd == (Bytes{0x10, 0x05, 0x00, 0x0A, 0x01}));  // ": 05 10 05 00 0A 01"
  CHECK_EQ(g.dev.cancels.size(), 1u);
  CHECK(g.dev.cancels[0] == (Bytes{0x60, 0x10, 0x05}));  // ": 03 60 10 05"
}

TEST(link_cob_class_frames_are_16bit) {
  Rig g;
  g.link.send(Cmd::PdoEventTimer, IdKind::Cob, 0x0186, Bytes{0x0A, 0x00});
  g.dev.step();
  const Bytes *cmd = g.dev.last(0x36);
  CHECK(cmd != nullptr);
  CHECK(*cmd == (Bytes{0x36, 0x86, 0x01, 0x0A, 0x00}));  // ": 05 36 86 01 0A 00"
  CHECK_EQ(g.dev.cancels.size(), 1u);
  CHECK(g.dev.cancels[0] == (Bytes{0x60, 0x36, 0x86, 0x01}));  // ": 04 60 36 86 01"
}

TEST(link_cancel_frame_form_follows_class) {
  Bytes f;
  // DynamicPDO 0x33: в кадре команды node-id, отмена — по COB-ID (4 байта).
  CHECK(cpm::Link::buildCancelFrame(f, 0x33, IdKind::Node, 0x0386));
  CHECK(f == (Bytes{0x3A, 4, 0x60, 0x33, 0x86, 0x03}));
  CHECK(cpm::Link::buildCancelFrame(f, 0x0E, IdKind::Node, 7));
  CHECK(f == (Bytes{0x3A, 3, 0x60, 0x0E, 0x07}));
  CHECK(!cpm::Link::buildCancelFrame(f, 0x3A, IdKind::Cob, 0x180));  // нет кадра отмены
}

TEST(link_no_cancel_frame_for_classes_without_one) {
  Rig g;
  g.link.send(Cmd::PdoInhibitTime, IdKind::Cob, 0x180, Bytes{0x14, 0x00});
  g.link.send(Cmd::MasterSendBootup, IdKind::None, 0);
  g.dev.step();
  CHECK(g.dev.cancels.empty());  // 0x3A и 0x49: у оригинала нет кадра отмены
}

TEST(link_option_cancel_after_send_off) {
  FakePort port;
  FakeClock clock;
  FakeDevice dev{port};
  cpm::LinkOptions opt;
  opt.cancelAfterSend = false;
  Link link{port, clock, 8, opt};
  port.openFlag = true;
  link.send(Cmd::NmtGetState, IdKind::Node, 7);
  dev.step();
  CHECK(dev.cancels.empty());
}

// --- ответы ---------------------------------------------------------------

TEST(link_status_ok_completes_request) {
  Rig g;
  Request &r = g.settle(g.link.send(Cmd::NmtChangeState, IdKind::Node, 7, Bytes{1}));
  CHECK(r.ready());
  CHECK(r.ok());
  CHECK_EQ(e(r.error()), e(Error::None));
  CHECK_EQ(r.status(), 0);
  CHECK_EQ(g.link.pendingCount(), 0u);
}

TEST(link_device_status_is_returned) {
  Rig g;
  g.dev.setStatus(0x0A, 9);  // статус устройства, например «узел не отвечает»
  Request &r = g.settle(g.link.send(Cmd::AddNode, IdKind::Node, 7, Bytes{2, 0, 0, 0, 0}));
  CHECK(r.ready());
  CHECK(!r.ok());
  CHECK_EQ(e(r.error()), e(Error::None));  // не ошибка библиотеки — слово устройства
  CHECK_EQ(r.status(), 9);
}

TEST(link_processing_status_keeps_waiting_and_cancels) {
  Rig g;
  g.dev.setStatus(0x0A, 0x28);  // '(' — выполняется
  Request &r = g.link.send(Cmd::AddNode, IdKind::Node, 7, Bytes{2, 0, 0, 0, 0});
  g.spin(2);  // spin 1: устройство отвечает '('; spin 2: библиотека читает и шлёт отмену
  CHECK(!r.ready());
  CHECK_EQ(g.dev.cancels.size(), 2u);       // после отправки + на '('
  g.port.feed(statusFrame(0x0A, 7, 0x28));  // устройство всё ещё выполняет
  g.spin(1);
  CHECK(!r.ready());
  CHECK_EQ(g.dev.cancels.size(), 3u);
  g.port.feed(statusFrame(0x0A, 7, 0x00));  // готово
  g.spin(1);
  CHECK(r.ready());
  CHECK(r.ok());
  CHECK_EQ(g.dev.cancels.size(), 3u);
}

TEST(link_timeout) {
  Rig g;
  Request &r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  g.dev.answer = false;
  g.clock.ms = 999;
  g.spin(1);
  CHECK(!r.ready());
  g.clock.ms = 1000;
  g.spin(1);
  CHECK(r.ready());
  CHECK_EQ(e(r.error()), e(Error::Timeout));
  CHECK_EQ(g.link.pendingCount(), 0u);
}

TEST(link_matches_concurrent_requests_by_id) {
  Rig g;
  g.dev.answer = false;
  Request &a = g.link.send(Cmd::NmtGetState, IdKind::Node, 3);
  Request &b = g.link.send(Cmd::NmtGetState, IdKind::Node, 9);
  g.port.feed(dataFrame(0x0F, 9, Bytes{5}));  // сначала отвечает узел 9
  g.link.poll();
  CHECK(!a.ready());
  CHECK(b.ready());
  CHECK(b.ok());
  CHECK_EQ(b.data().size(), 1u);
  CHECK_EQ(b.data()[0], 5);
  g.port.feed(dataFrame(0x0F, 3, Bytes{4}));
  g.link.poll();
  CHECK(a.ready());
  CHECK_EQ(a.data()[0], 4);
}

TEST(link_unmatched_reply_is_dropped) {
  Rig g;
  g.dev.answer = false;
  Request &a = g.link.send(Cmd::NmtGetState, IdKind::Node, 3);
  g.link.send(Cmd::NmtGetState, IdKind::Node, 9);
  g.port.feed(dataFrame(0x0F, 5, Bytes{1}));  // два запроса класса, id ни одному не подходит
  g.link.poll();
  CHECK(!a.ready());
  CHECK_EQ(g.link.pendingCount(), 2u);
}

TEST(link_single_request_matches_any_id) {
  Rig g;
  // Класс 0x05 уходит без id, устройство отвечает с id = node-id мастера.
  Request &r = g.link.send(Cmd::GetFirmwareVersion, IdKind::None, 0);
  g.port.feed(dataFrame(0x05, 0, Bytes{0x01, 0x02}));
  g.link.poll();
  CHECK(r.ready());
  CHECK(r.ok());
  CHECK(r.data() == (Bytes{0x01, 0x02}));
}

TEST(link_cob_data_frame_has_4byte_header) {
  Rig g;
  g.dev.on(0x31, [](const Bytes &) { return std::vector<Bytes>{dataPayload(0x31, 0x0205, Bytes{0xDE, 0xAD})}; });
  Request &r = g.settle(g.link.send(Cmd::PdoRemote, IdKind::Cob, 0x0205, Bytes{0x00}));
  CHECK(r.ready());
  CHECK(r.ok());
  CHECK(r.data() == (Bytes{0xDE, 0xAD}));
}

TEST(link_short_reply_is_bad_reply) {
  Rig g;
  g.dev.answer = false;
  Request &r = g.link.send(Cmd::PdoRemote, IdKind::Cob, 0x0205, Bytes{0x00});
  g.port.feed(frame(Bytes{0x31, 0x05, 0x02}));  // короче 4-байтного заголовка
  g.link.poll();
  CHECK(r.ready());
  CHECK_EQ(e(r.error()), e(Error::BadReply));
}

// --- SDO ------------------------------------------------------------------

TEST(link_sdo_read_trims_header) {
  Rig g;
  // ": 0B 10 05 FF 43 0A 00 01 11 22 33 44" — expedited-ответ
  g.dev.on(0x10, [](const Bytes &) {
    return std::vector<Bytes>{Bytes{0x10, 0x05, 0xFF, 0x43, 0x0A, 0x00, 0x01, 0x11, 0x22, 0x33, 0x44}};
  });
  Request &r = g.settle(g.link.send(Cmd::SdoRead, IdKind::Node, 5, Bytes{0x00, 0x0A, 0x01}));
  CHECK(r.ready());
  CHECK(r.ok());
  CHECK(r.data() == (Bytes{0x11, 0x22, 0x33, 0x44}));
}

TEST(link_sdo_abort) {
  Rig g;
  g.dev.on(0x10, [](const Bytes &) {
    return std::vector<Bytes>{Bytes{0x10, 0x05, 0x80, 0x80, 0x20, 0x00, 0x01, 0x00, 0x00, 0x09, 0x06}};
  });
  Request &r = g.settle(g.link.send(Cmd::SdoRead, IdKind::Node, 5, Bytes{0x00, 0x20, 0x01}));
  CHECK(r.ready());
  CHECK(!r.ok());
  CHECK_EQ(e(r.error()), e(Error::Aborted));
  CHECK(r.data() == (Bytes{0x00, 0x00, 0x09, 0x06}));
}

TEST(link_sdo_write_ack_and_abort) {
  Rig g;
  g.dev.on(0x11, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x11, 0x05, 0xFF, 0x60, 0x10, 0x10, 0x03}}; });
  Request &ok = g.settle(g.link.send(Cmd::SdoWrite, IdKind::Node, 5, Bytes{0x10, 0x10, 0x03, 0x00, 0x00}));
  CHECK(ok.ready());
  CHECK(ok.ok());
  CHECK(ok.data().empty());

  g.dev.on(0x11, [](const Bytes &) {
    return std::vector<Bytes>{Bytes{0x11, 0x05, 0x80, 0x80, 0x10, 0x10, 0x03, 0x00, 0x00, 0x09, 0x06}};
  });
  Request &ab = g.settle(g.link.send(Cmd::SdoWrite, IdKind::Node, 5, Bytes{0x10, 0x10, 0x03, 0x00, 0x00}));
  CHECK_EQ(e(ab.error()), e(Error::Aborted));
}

// Сегментированное чтение 3000 байт: по 240 байт данных в сегменте, как в log.dev.log seg_read
// (заголовок 11 байт + 240 = 251 = LEN 0xFB реального устройства).
TEST(link_sdo_segmented_read) {
  Rig g;
  const uint32_t total = 3000;
  const size_t kSegData = 240;
  size_t offset = 0;
  Bytes expected(total);
  for (uint32_t i = 0; i < total; i++)
    expected[i] = static_cast<uint8_t>(i * 7);
  // Один сегмент: [0x10][node][x]['A'|0][ih][il][sub][total32][данные]
  const auto nextSeg = [&]() -> Bytes {
    if (offset >= total)
      return Bytes();
    Bytes p{0x10, 0x05, 0xFF, offset == 0 ? static_cast<uint8_t>('A') : uint8_t{0x00}, 0x21, 0x00, 0x02};
    cpm::putLe32(p, total);
    const size_t n = total - offset < kSegData ? total - offset : kSegData;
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
  Request &r = g.link.send(Cmd::SdoRead, IdKind::Node, 5, Bytes{0x00, 0x21, 0x02});
  size_t turns = 0;
  while (!r.ready() && turns++ < 100)
    g.spin();
  CHECK(r.ready());
  CHECK(r.ok());
  CHECK(r.data() == expected);
  CHECK_EQ(g.dev.segNexts.size(), (total + kSegData - 1) / kSegData - 1);  // по запросу на каждый сегмент, кроме последнего
  CHECK(g.dev.segNexts[0] == (Bytes{0x22, 0x05}));
}

TEST(link_sdo_segmented_limit) {
  Rig g;
  g.dev.on(0x10, [](const Bytes &) {
    Bytes p{0x10, 0x05, 0xFF, 'A', 0x21, 0x00, 0x02, 0x01, 0x00, 0x00, 0x01};  // total = 16 МиБ + 1
    return std::vector<Bytes>{p};
  });
  Request &r = g.settle(g.link.send(Cmd::SdoRead, IdKind::Node, 5));
  CHECK_EQ(e(r.error()), e(Error::LimitExceeded));
}

TEST(link_sdo_segment_overflow_is_bad_reply) {
  Rig g;
  g.dev.on(0x10, [](const Bytes &) {
    Bytes p{0x10, 0x05, 0xFF, 'A', 0x21, 0x00, 0x02, 0x02, 0x00, 0x00, 0x00, 1, 2, 3};  // total = 2, данных 3
    return std::vector<Bytes>{p};
  });
  Request &r = g.settle(g.link.send(Cmd::SdoRead, IdKind::Node, 5));
  CHECK_EQ(e(r.error()), e(Error::BadReply));
}

// --- PDO / EMCY: флаг «данных нет» ---------------------------------------

TEST(link_pdo_last_data_and_no_data) {
  Rig g;
  g.dev.on(0x38, [](const Bytes &) { return std::vector<Bytes>{dataPayload(0x38, 0x0205, Bytes{0xFF})}; });
  Request &empty = g.settle(g.link.send(Cmd::GetPdoLastData, IdKind::Cob, 0x0205));
  CHECK_EQ(e(empty.error()), e(Error::NoData));
  CHECK(empty.data().empty());

  g.dev.on(0x38, [](const Bytes &) { return std::vector<Bytes>{dataPayload(0x38, 0x0205, Bytes{0x01, 0xDE, 0xAD})}; });
  Request &full = g.settle(g.link.send(Cmd::GetPdoLastData, IdKind::Cob, 0x0205));
  CHECK(full.ok());
  CHECK(full.data() == (Bytes{0xDE, 0xAD}));  // флаг IsNew снят
}

TEST(link_emcy_last_and_no_data) {
  Rig g;
  g.dev.on(0x1B, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x1B, 0x05, 0x00, 0xFF}}; });
  Request &empty = g.settle(g.link.send(Cmd::ReadLastEmcy, IdKind::Node, 5));
  CHECK_EQ(e(empty.error()), e(Error::NoData));

  g.dev.on(0x1B, [](const Bytes &) { return std::vector<Bytes>{Bytes{0x1B, 0x05, 0x00, 0x01, 1, 2, 3, 4, 5, 6, 7, 8}}; });
  Request &full = g.settle(g.link.send(Cmd::ReadLastEmcy, IdKind::Node, 5));
  CHECK(full.ok());
  CHECK(full.data() == (Bytes{1, 2, 3, 4, 5, 6, 7, 8}));
}

// --- события 0x40 ----------------------------------------------------------

TEST(link_events_are_parsed) {
  Rig g;
  std::vector<Event> events;
  g.link.setEventSink([&](const Event &ev) { events.push_back(ev); });
  g.port.feed(frame(Bytes{0x40, 0x00, 0x00, 0x40, 0x07}));
  g.port.feed(frame(Bytes{0x40, 0x00, 0x00, 0x20, 0x01, 2, 3, 4, 5, 6, 7, 8, 3}));  // узел 1, 8 байт
  g.port.feed(frame(Bytes{0x40, 0x00, 0x00, 0x10, 0x03, 0x02}));
  g.port.feed(frame(Bytes{0x40, 0x00, 0x00, 0x08, 0x00, 0x05, 0x60, 0x01}));
  g.port.feed(frame(Bytes{0x40, 0x00, 0x00, 0x04, 0x05, 0x00, 0x05, 0x60, 0x02, 0xAA}));
  g.port.feed(frame(Bytes{0x40, 0x00, 0x00, 0x02, 0x85, 0x03}));
  g.port.feed(frame(Bytes{0x40, 0x00, 0x00, 0x01, 0x05, 0x02, 0x03, 0xDE, 0xAD, 0xBE}));
  const size_t n = g.link.poll();
  CHECK_EQ(n, 7u);
  CHECK_EQ(events.size(), 7u);

  const auto &boot = std::get<cpm::BootUpEvent>(events[0]);
  CHECK_EQ(boot.node.value, 7);
  const auto &emcy = std::get<cpm::EmcyEvent>(events[1]);
  CHECK_EQ(emcy.node.value, 1);
  CHECK(emcy.data == (std::array<uint8_t, 8>{2, 3, 4, 5, 6, 7, 8, 3}));
  const auto &nmt = std::get<cpm::NmtErrorEvent>(events[2]);
  CHECK_EQ(nmt.node.value, 3);
  CHECK_EQ(nmt.mode, 2);
  const auto &rd = std::get<cpm::SdoReadEvent>(events[3]);
  CHECK_EQ(rd.index, 0x6005);
  CHECK_EQ(rd.sub, 1);
  const auto &wr = std::get<cpm::SdoWriteEvent>(events[4]);
  CHECK_EQ(wr.index, 0x6005);
  CHECK_EQ(wr.sub, 2);
  CHECK(wr.data == (Bytes{0xAA}));
  CHECK_EQ(std::get<cpm::RemotePdoEvent>(events[5]).cobId.value, 0x0385);
  const auto &rx = std::get<cpm::RxPdoEvent>(events[6]);
  CHECK_EQ(rx.cobId.value, 0x0205);
  CHECK(rx.data == (Bytes{0xDE, 0xAD, 0xBE}));
}

TEST(link_events_combined_mask_and_garbage_between_frames) {
  Rig g;
  std::vector<Event> events;
  g.link.setEventSink([&](const Event &ev) { events.push_back(ev); });
  // маска 0x60 = BootUp + EMCY, поля подряд; вокруг — мусор
  Bytes all{0x00, 0x0D};
  const Bytes f = frame(Bytes{0x40, 0x00, 0x00, 0x60, 0x07, 0x02, 1, 2, 3, 4, 5, 6, 7, 8, 9});
  all.insert(all.end(), f.begin(), f.end());
  all.push_back(0x0A);
  g.port.feed(all);
  CHECK_EQ(g.link.poll(), 2u);
  CHECK_EQ(events.size(), 2u);
  CHECK_EQ(std::get<cpm::EmcyEvent>(events[1]).node.value, 2);
}

// --- keep-alive ------------------------------------------------------------

TEST(link_keep_alive_period) {
  Rig g;
  g.link.setKeepAliveEnabled(true);
  g.clock.ms = 4;
  g.link.poll();
  CHECK(g.dev.raw.empty());  // период ещё не истёк
  g.clock.ms = 5;
  g.link.poll();
  g.dev.step();
  CHECK_EQ(g.dev.raw.size(), 1u);
  CHECK(g.dev.raw[0] == (Bytes{0x40}));  // ": 01 40"
  g.clock.ms = 9;
  g.link.poll();
  g.dev.step();
  CHECK_EQ(g.dev.raw.size(), 1u);
  g.link.setKeepAliveEnabled(false);
  g.clock.ms = 20;
  g.link.poll();
  g.dev.step();
  CHECK_EQ(g.dev.raw.size(), 1u);
}

// --- пул, отказы, отмена ---------------------------------------------------

TEST(link_pool_exhaustion_and_release) {
  FakePort port;
  FakeClock clock;
  Link link{port, clock, 2};
  port.openFlag = true;
  Request &a = link.send(Cmd::NmtGetState, IdKind::Node, 1);
  Request &b = link.send(Cmd::NmtGetState, IdKind::Node, 2);
  Request &c = link.send(Cmd::NmtGetState, IdKind::Node, 3);
  CHECK(!a.ready());
  CHECK(!b.ready());
  CHECK(c.ready());
  CHECK_EQ(e(c.error()), e(Error::PoolExhausted));
  a.release();  // Pending -> отменяется и освобождается
  CHECK_EQ(e(a.state()), e(Request::State::Free));
  CHECK_EQ(link.pendingCount(), 1u);
  Request &d = link.send(Cmd::NmtGetState, IdKind::Node, 4);
  CHECK(!d.ready());
}

TEST(link_port_closed_and_send_failure) {
  FakePort port;
  FakeClock clock;
  Link link{port, clock};
  Request &closed = link.send(Cmd::NmtGetState, IdKind::Node, 1);
  CHECK_EQ(e(closed.error()), e(Error::PortClosed));
  port.openFlag = true;
  port.failWrite = true;
  Request &failed = link.send(Cmd::NmtGetState, IdKind::Node, 1);
  CHECK(failed.ready());
  CHECK_EQ(e(failed.error()), e(Error::SendFailed));
  CHECK_EQ(link.pendingCount(), 0u);
}

TEST(link_param_limit) {
  Rig g;
  Request &r = g.link.send(Cmd::InstallPdoList, IdKind::Node, 7, Bytes(255, 0));
  CHECK(r.ready());
  CHECK_EQ(e(r.error()), e(Error::LimitExceeded));
}

TEST(link_user_cancel) {
  Rig g;
  g.dev.answer = false;
  Request &r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  g.dev.step();
  CHECK_EQ(g.dev.cancels.size(), 1u);
  r.cancel();
  CHECK(r.ready());
  CHECK_EQ(e(r.error()), e(Error::Cancelled));
  g.dev.step();
  CHECK_EQ(g.dev.cancels.size(), 2u);  // отмена пользователем — ещё один кадр
}

TEST(link_completion_called_once_and_may_send) {
  Rig g;
  int calls = 0;
  Request *second = nullptr;
  Request &r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  r.setCompletion([&](Request &) {
    calls++;
    second = &g.link.send(Cmd::NmtGetState, IdKind::Node, 8);  // новый запрос из колбэка
  });
  g.spin(3);
  CHECK_EQ(calls, 1);
  CHECK(second != nullptr);
  CHECK(second->ready());
  CHECK(second->ok());
  second->release();
}

TEST(link_manual_request_begin_complete) {
  Rig g;
  Request *m = g.link.begin();
  CHECK(m != nullptr);
  CHECK(!m->ready());
  g.clock.ms = 100000;  // таймаут на него не действует
  g.link.poll();
  CHECK(!m->ready());
  g.link.complete(*m, Error::None, 0x33);
  CHECK(m->ready());
  CHECK_EQ(e(m->error()), e(Error::None));
  CHECK_EQ(m->status(), 0x33);          // статус устройства передан как есть
  g.link.complete(*m, Error::Timeout);  // повторно — игнорируется
  CHECK_EQ(e(m->error()), e(Error::None));
}

TEST(link_fragmented_input) {
  Rig g;
  g.port.readChunk = 1;  // по байту за чтение
  Request &r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  g.dev.answer = false;
  g.port.feed(dataFrame(0x0F, 7, Bytes{127}));
  g.spin(1);
  CHECK(r.ready());
  CHECK(r.ok());
  CHECK_EQ(r.data()[0], 127);
}
