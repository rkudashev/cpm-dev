//=========================================================================//
// ТЕСТЫ: Link — кадры, сопоставление, таймауты, сегменты, события           //
//=========================================================================//
// Формы кадров сверяются с записями трафика оригинальной DLL
// (I7565CPM_reconstructed/test/test_runs/*/log.dev.log).

#include "cpm/Decode.hpp"
#include "cpm/Link.hpp"

#include "FakePort.hpp"
#include "test_framework.hpp"

using cpm::Bytes;
using cpm::Cmd;
using cpm::DataView;
using cpm::Error;
using cpm::EventKind;
using cpm::Frame;
using cpm::IdKind;
using cpm::Link;
using cpm::LinkOptions;
using cpm::milliseconds;
using cpm::ReplyForm;
using cpm::replyForm;
using cpm::Request;
using cpm::test::EventLog;
using cpm::test::FakeClock;
using cpm::test::FakeDevice;
using cpm::test::FakePort;
using cpm::test::TestCase;
using cpm::test::TestContext;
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
  void spin(std::size_t n = 1) {
    for (std::size_t i = 0; i < n; i++) {
      link.poll();
      dev.step();
      clock.ms++;
    }
  }

  // Крутить, пока запрос не готов (не больше max оборотов).
  Request &settle(Request &r, std::size_t max = 50) {
    std::size_t turns = 0;
    while (!r.ready() && turns < max) {
      spin();
      turns++;
    }
    return r;
  }

  // То же для временного дескриптора: g.settle(link.send(...)).
  Request settle(Request &&r, std::size_t max = 50) {
    Request v = r;
    settle(v, max);
    return v;
  }
};

// --- исходящие кадры -------------------------------------------------------

void linkSendBuildsCommandAndCancelFrames(TestContext &t) {
  Rig g;
  Bytes params = bytes({0x00, 0x0A, 0x01});
  Request r = g.link.send(Cmd::SdoRead, IdKind::Node, 5, DataView(params));
  check(t, !r.ready(), "запрос в полёте");
  checkEq<std::size_t>(t, g.link.pendingCount(), 1, "один в полёте");
  g.dev.step();
  check(t, g.dev.last(0x10) != nullptr && *g.dev.last(0x10) == bytes({0x10, 0x05, 0x00, 0x0A, 0x01}), ": 05 10 05 00 0A 01");
  checkEq<std::size_t>(t, g.dev.cancels.size(), 1, "один кадр отмены");
  check(t, g.dev.cancels[0] == bytes({0x60, 0x10, 0x05}), ": 03 60 10 05");
}

void linkCobClassFramesAre16Bit(TestContext &t) {
  Rig g;
  g.link.send(Cmd::PdoEventTimer, IdKind::Cob, 0x0186, DataView(bytes({0x0A, 0x00})));
  g.dev.step();
  check(t, g.dev.last(0x36) != nullptr && *g.dev.last(0x36) == bytes({0x36, 0x86, 0x01, 0x0A, 0x00}), ": 05 36 86 01 0A 00");
  checkEq<std::size_t>(t, g.dev.cancels.size(), 1, "один кадр отмены");
  check(t, g.dev.cancels[0] == bytes({0x60, 0x36, 0x86, 0x01}), ": 04 60 36 86 01");
}

void linkCancelFrameFormFollowsClass(TestContext &t) {
  Bytes f;
  // DynamicPDO 0x33: в кадре команды node-id, отмена — по COB-ID (4 байта).
  check(t, Link::buildCancelFrame(f, 0x33, IdKind::Node, 0x0386), "0x33: кадр отмены есть");
  check(t, f == bytes({0x3A, 4, 0x60, 0x33, 0x86, 0x03}), "0x33: отмена по COB-ID");
  check(t, Link::buildCancelFrame(f, 0x0E, IdKind::Node, 7), "0x0E: кадр отмены есть");
  check(t, f == bytes({0x3A, 3, 0x60, 0x0E, 0x07}), "0x0E: отмена по node-id");
  check(t, !Link::buildCancelFrame(f, 0x3A, IdKind::Cob, 0x180), "0x3A: кадра отмены нет");
}

void linkNoCancelFrameForClassesWithoutOne(TestContext &t) {
  Rig g;
  g.link.send(Cmd::PdoInhibitTime, IdKind::Cob, 0x180, DataView(bytes({0x14, 0x00})));
  g.link.send(Cmd::MasterSendBootup, IdKind::None, 0);
  g.dev.step();
  check(t, g.dev.cancels.empty(), "0x3A и 0x49: у оригинала нет кадра отмены");
}

// --- сборка кадров и формы ответов ------------------------------------------

void linkFrameBuilders(TestContext &t) {
  Bytes f;
  check(t, Frame::command(f, 0x10, IdKind::Node, 5, DataView(bytes({0x00, 0x0A, 0x01}))), "команда: влезает в кадр");
  check(t, f == bytes({0x3A, 0x05, 0x10, 0x05, 0x00, 0x0A, 0x01}), "команда node: : 05 10 05 00 0A 01");
  f.clear();
  check(t, Frame::command(f, 0x36, IdKind::Cob, 0x0186, DataView(bytes({0x0A, 0x00}))), "команда COB-ID");
  check(t, f == bytes({0x3A, 0x05, 0x36, 0x86, 0x01, 0x0A, 0x00}), "команда COB-ID: : 05 36 86 01 0A 00");
  f.clear();
  check(t, Frame::command(f, 0x08, IdKind::None, 0, DataView(bytes({0, 0}))), "команда без id");
  check(t, f == bytes({0x3A, 0x03, 0x08, 0x00, 0x00}), "команда без id: : 03 08 00 00");
  Bytes big;
  for (std::size_t i = 0; i < cpm::kFramePayloadMax; i++) {
    big.push_back(0);
  }
  check(t, !Frame::command(f, 0x0A, IdKind::Node, 7, DataView(big)), "класс + id + 255 байт — не влезает");
  check(t, f == bytes({0x3A, 0x03, 0x08, 0x00, 0x00}), "при отказе out не меняется");
  f.clear();
  Frame::cancel(f, 0x33, IdKind::Node, 0x0386);
  check(t, f == bytes({0x3A, 0x04, 0x60, 0x33, 0x86, 0x03}), "отмена COB-ID-класса: 4 байта");
  f.clear();
  Frame::cancel(f, 0x0E, IdKind::Node, 7);
  check(t, f == bytes({0x3A, 0x03, 0x60, 0x0E, 0x07}), "отмена класса узла: 3 байта");
  f.clear();
  Frame::tagOnly(f, 0x40);
  check(t, f == bytes({0x3A, 0x01, 0x40}), "тег: : 01 40");
}

void linkReplyFormTable(TestContext &t) {
  checkEq<int>(t, static_cast<int>(replyForm(0x10)), static_cast<int>(ReplyForm::SegmentedSdo), "SDO read — сегментный");
  checkEq<int>(t, static_cast<int>(replyForm(0x11)), static_cast<int>(ReplyForm::Sdo), "SDO write — SDO");
  checkEq<int>(t, static_cast<int>(replyForm(0x38)), static_cast<int>(ReplyForm::NoDataFlag), "PDO last data — флаг IsNew");
  checkEq<int>(t, static_cast<int>(replyForm(0x1B)), static_cast<int>(ReplyForm::NoDataFlag), "EMCY — флаг IsNew");
  checkEq<int>(t, static_cast<int>(replyForm(0x0A)), static_cast<int>(ReplyForm::Plain), "AddNode — как есть");
  checkEq<int>(t, static_cast<int>(replyForm(0x30)), static_cast<int>(ReplyForm::Plain), "PdoWrite — как есть");
}

void linkOptionCancelAfterSendOff(TestContext &t) {
  FakePort port;
  FakeClock clock;
  FakeDevice dev{port};
  LinkOptions opt;
  opt.cancelAfterSend = false;
  Link link{port, clock, opt};
  port.openFlag = true;
  link.send(Cmd::NmtGetState, IdKind::Node, 7);
  dev.step();
  check(t, dev.cancels.empty(), "cancelAfterSend = false: отмена не шлётся");
}

// --- ответы ---------------------------------------------------------------

void linkStatusOkCompletesRequest(TestContext &t) {
  Rig g;
  Request r = g.settle(g.link.send(Cmd::NmtChangeState, IdKind::Node, 7, DataView(bytes({1}))));
  check(t, r.ready(), "запрос готов");
  check(t, r.ok(), "успех");
  checkEq<int>(t, e(r.error()), e(Error::None), "нет ошибки");
  checkEq<int>(t, r.status(), 0, "статус 0");
  checkEq<std::size_t>(t, g.link.pendingCount(), 0, "ничего в полёте");
}

void linkDeviceStatusIsReturned(TestContext &t) {
  Rig g;
  g.dev.setStatus(0x0A, 9);  // статус устройства, например «узел не отвечает»
  Request r = g.settle(g.link.send(Cmd::AddNode, IdKind::Node, 7, DataView(bytes({2, 0, 0, 0, 0}))));
  check(t, r.ready(), "запрос готов");
  check(t, !r.ok(), "не успех");
  checkEq<int>(t, e(r.error()), e(Error::None), "не ошибка библиотеки — слово устройства");
  checkEq<int>(t, r.status(), 9, "статус устройства");
}

void linkProcessingStatusKeepsWaitingAndCancels(TestContext &t) {
  Rig g;
  g.dev.setStatus(0x0A, 0x28);  // '(' — выполняется
  Request r = g.link.send(Cmd::AddNode, IdKind::Node, 7, DataView(bytes({2, 0, 0, 0, 0})));
  g.spin(2);  // spin 1: устройство отвечает '('; spin 2: библиотека читает и шлёт отмену
  check(t, !r.ready(), "'(' не завершает запрос");
  checkEq<std::size_t>(t, g.dev.cancels.size(), 2, "после отправки + на '('");
  g.port.feed(DataView(statusFrame(0x0A, 7, 0x28)));  // устройство всё ещё выполняет
  g.spin(1);
  check(t, !r.ready(), "всё ещё выполняется");
  checkEq<std::size_t>(t, g.dev.cancels.size(), 3, "отмена на второй '('");
  g.port.feed(DataView(statusFrame(0x0A, 7, 0x00)));  // готово
  g.spin(1);
  check(t, r.ready(), "готово");
  check(t, r.ok(), "успех");
  checkEq<std::size_t>(t, g.dev.cancels.size(), 3, "на финальный статус отмена не шлётся");
}

void linkTimeout(TestContext &t) {
  Rig g;
  Request r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  g.dev.answer = false;
  g.clock.ms = 999;
  g.spin(1);
  check(t, !r.ready(), "до таймаута запрос в полёте");
  g.clock.ms = 1000;
  g.spin(1);
  check(t, r.ready(), "по таймауту запрос завершён");
  checkEq<int>(t, e(r.error()), e(Error::Timeout), "Timeout");
  checkEq<std::size_t>(t, g.link.pendingCount(), 0, "ничего в полёте");
}

void linkRequestOutcomes(TestContext &t) {
  Rig g;
  Request ok = g.settle(g.link.send(Cmd::NmtGetState, IdKind::Node, 1));
  checkEq<int>(t, e(ok.state()), e(Request::State::Completed), "ответ со статусом 0 — Completed");
  check(t, ok.ok(), "Completed со статусом 0 — ok()");

  g.dev.setStatus(0x0A, 9);  // слово устройства: запрос завершён, но не успешен
  Request st = g.settle(g.link.send(Cmd::AddNode, IdKind::Node, 1));
  checkEq<int>(t, e(st.state()), e(Request::State::Completed), "ответ со статусом 9 — Completed");
  check(t, !st.ok(), "статус 9 — не ok()");

  g.dev.answer = false;
  Request slow = g.link.send(Cmd::NmtGetState, IdKind::Node, 2);
  g.clock.ms += 1000;
  g.spin(1);
  checkEq<int>(t, e(slow.state()), e(Request::State::TimedOut), "таймаут — TimedOut");

  Request cancelled = g.link.send(Cmd::NmtGetState, IdKind::Node, 3);
  cancelled.cancel();
  checkEq<int>(t, e(cancelled.state()), e(Request::State::Cancelled), "cancel() — Cancelled");

  Request aborted = g.link.send(Cmd::NmtGetState, IdKind::Node, 4);
  g.link.abortAll(Error::Cancelled);
  checkEq<int>(t, e(aborted.state()), e(Request::State::Cancelled), "abortAll(Cancelled) — Cancelled");

  Request rejected = g.link.reject(Error::PortClosed, Cmd::NmtGetState);
  checkEq<int>(t, e(rejected.state()), e(Request::State::Failed), "отказ без слота — Failed");
  g.port.failWrite = true;
  Request failed = g.link.send(Cmd::NmtGetState, IdKind::Node, 5);
  checkEq<int>(t, e(failed.state()), e(Request::State::Failed), "ошибка записи — Failed");
  failed.release();
  checkEq<int>(t, e(failed.state()), e(Request::State::Free), "release() — Free");
}

void linkMatchesConcurrentRequestsById(TestContext &t) {
  Rig g;
  g.dev.answer = false;
  Request a = g.link.send(Cmd::NmtGetState, IdKind::Node, 3);
  Request b = g.link.send(Cmd::NmtGetState, IdKind::Node, 9);
  g.port.feed(DataView(dataFrame(0x0F, 9, DataView(bytes({5})))));  // сначала отвечает узел 9
  g.link.poll();
  check(t, !a.ready(), "узел 3 ещё ждёт");
  check(t, b.ready(), "узел 9 получил ответ");
  check(t, b.ok(), "успех");
  checkEq<std::size_t>(t, b.data().size(), 1, "1 байт данных");
  check(t, !b.data().empty() && b.data()[0] == 5, "данные узла 9");
  g.port.feed(DataView(dataFrame(0x0F, 3, DataView(bytes({4})))));
  g.link.poll();
  check(t, a.ready(), "узел 3 получил ответ");
  check(t, !a.data().empty() && a.data()[0] == 4, "данные узла 3");
}

void linkUnmatchedReplyIsDropped(TestContext &t) {
  Rig g;
  g.dev.answer = false;
  Request a = g.link.send(Cmd::NmtGetState, IdKind::Node, 3);
  g.link.send(Cmd::NmtGetState, IdKind::Node, 9);
  g.port.feed(DataView(dataFrame(0x0F, 5, DataView(bytes({1})))));  // два запроса класса, id ни одному не подходит
  g.link.poll();
  check(t, !a.ready(), "чужой ответ отброшен");
  checkEq<std::size_t>(t, g.link.pendingCount(), 2, "оба в полёте");
}

void linkSingleRequestMatchesAnyId(TestContext &t) {
  Rig g;
  // Класс 0x05 уходит без id, устройство отвечает с id = node-id мастера.
  Request r = g.link.send(Cmd::GetFirmwareVersion, IdKind::None, 0);
  g.port.feed(DataView(dataFrame(0x05, 0, DataView(bytes({0x01, 0x02})))));
  g.link.poll();
  check(t, r.ready(), "готово");
  check(t, r.ok(), "успех");
  check(t, r.data() == DataView(bytes({0x01, 0x02})), "данные ответа");
}

void linkCobDataFrameHas4ByteHeader(TestContext &t) {
  Rig g;
  Bytes reply = dataPayload(0x31, 0x0205, DataView(bytes({0xDE, 0xAD})));
  g.dev.on(0x31, &replyBytes, &reply);
  Request r = g.settle(g.link.send(Cmd::PdoRemote, IdKind::Cob, 0x0205, DataView(bytes({0x00}))));
  check(t, r.ready(), "готово");
  check(t, r.ok(), "успех");
  check(t, r.data() == DataView(bytes({0xDE, 0xAD})), "4-байтный заголовок отрезан");
}

void linkShortReplyIsBadReply(TestContext &t) {
  Rig g;
  g.dev.answer = false;
  Request r = g.link.send(Cmd::PdoRemote, IdKind::Cob, 0x0205, DataView(bytes({0x00})));
  g.port.feed(DataView(frameOf(DataView(bytes({0x31, 0x05, 0x02})))));  // короче 4-байтного заголовка
  g.link.poll();
  check(t, r.ready(), "готово");
  checkEq<int>(t, e(r.error()), e(Error::BadReply), "BadReply");
}

// --- SDO ------------------------------------------------------------------

void linkSdoReadTrimsHeader(TestContext &t) {
  Rig g;
  // ": 0B 10 05 FF 43 0A 00 01 11 22 33 44" — expedited-ответ
  Bytes reply = bytes({0x10, 0x05, 0xFF, 0x43, 0x0A, 0x00, 0x01, 0x11, 0x22, 0x33, 0x44});
  g.dev.on(0x10, &replyBytes, &reply);
  Request r = g.settle(g.link.send(Cmd::SdoRead, IdKind::Node, 5, DataView(bytes({0x00, 0x0A, 0x01}))));
  check(t, r.ready(), "готово");
  check(t, r.ok(), "успех");
  check(t, r.data() == DataView(bytes({0x11, 0x22, 0x33, 0x44})), "заголовок SDO отрезан");
}

void linkSdoAbort(TestContext &t) {
  Rig g;
  Bytes reply = bytes({0x10, 0x05, 0x80, 0x80, 0x20, 0x00, 0x01, 0x00, 0x00, 0x09, 0x06});
  g.dev.on(0x10, &replyBytes, &reply);
  Request r = g.settle(g.link.send(Cmd::SdoRead, IdKind::Node, 5, DataView(bytes({0x00, 0x20, 0x01}))));
  check(t, r.ready(), "готово");
  check(t, !r.ok(), "не успех");
  checkEq<int>(t, e(r.error()), e(Error::Aborted), "Aborted");
  check(t, r.data() == DataView(bytes({0x00, 0x00, 0x09, 0x06})), "код abort");
}

void linkSdoWriteAckAndAbort(TestContext &t) {
  Rig g;
  Bytes ack = bytes({0x11, 0x05, 0xFF, 0x60, 0x10, 0x10, 0x03});
  g.dev.on(0x11, &replyBytes, &ack);
  Bytes params = bytes({0x10, 0x10, 0x03, 0x00, 0x00});
  Request ok = g.settle(g.link.send(Cmd::SdoWrite, IdKind::Node, 5, DataView(params)));
  check(t, ok.ready(), "готово");
  check(t, ok.ok(), "успех");
  check(t, ok.data().empty(), "тело ответа на запись не возвращается");

  Bytes abort = bytes({0x11, 0x05, 0x80, 0x80, 0x10, 0x10, 0x03, 0x00, 0x00, 0x09, 0x06});
  g.dev.on(0x11, &replyBytes, &abort);
  Request ab = g.settle(g.link.send(Cmd::SdoWrite, IdKind::Node, 5, DataView(params)));
  checkEq<int>(t, e(ab.error()), e(Error::Aborted), "Aborted");
}

// Сегментированное чтение: по 240 байт данных в сегменте, как в log.dev.log seg_read
// (заголовок 11 байт + 240 = 251 = LEN 0xFB реального устройства).
struct SegSource {
  std::uint32_t total = 0;
  std::size_t offset = 0;
  cpm::FixedArray<std::uint8_t, 4096> expected;
};

// Один сегмент: [0x10][node][x]['A'|0][ih][il][sub][total32][данные]
void emitNextSegment(FakePort &port, DataView, void *ctx) {
  SegSource &s = *static_cast<SegSource *>(ctx);
  if (s.offset < s.total) {
    Bytes p = bytes({0x10, 0x05, 0xFF, static_cast<std::uint8_t>(s.offset == 0 ? 0x41 : 0x00), 0x21, 0x00, 0x02});
    cpm::putLe32(p, s.total);
    const std::size_t left = s.total - s.offset;
    const std::size_t n = left < 240 ? left : 240;
    for (std::size_t i = 0; i < n; i++) {
      p.push_back(s.expected[s.offset + i]);
    }
    s.offset += n;
    const Bytes reply = frameOf(DataView(p));
    port.feed(DataView(reply));
  }
}

void fillExpected(SegSource &s, std::uint32_t total) {
  s.total = total;
  s.offset = 0;
  s.expected.clear();
  for (std::uint32_t i = 0; i < total; i++) {
    s.expected.push_back(static_cast<std::uint8_t>(i * 7u));
  }
}

void linkSdoSegmentedRead(TestContext &t) {
  Rig g;
  SegSource s;
  fillExpected(s, 3000);
  g.dev.on(0x10, &emitNextSegment, &s);
  g.dev.onSegNext(&emitNextSegment, &s);
  Request r = g.link.send(Cmd::SdoRead, IdKind::Node, 5, DataView(bytes({0x00, 0x21, 0x02})));
  std::size_t turns = 0;
  while (!r.ready() && turns < 100) {
    g.spin();
    turns++;
  }
  check(t, r.ready(), "готово");
  check(t, r.ok(), "успех");
  check(t, r.data() == DataView(s.expected), "сегменты собраны в один блок");
  // по запросу на каждый сегмент, кроме последнего
  checkEq<std::size_t>(t, g.dev.segNexts.size(), (3000 + 240 - 1) / 240 - 1, "число запросов следующего сегмента");
  check(t, !g.dev.segNexts.empty() && g.dev.segNexts[0] == bytes({0x22, 0x05}), ": 02 22 05");
}

void linkSdoSegmentedLimit(TestContext &t) {
  Rig g;
  Bytes reply = bytes({0x10, 0x05, 0xFF, 0x41, 0x21, 0x00, 0x02, 0x01, 0x00, 0x00, 0x01});  // total = 16 МиБ + 1
  g.dev.on(0x10, &replyBytes, &reply);
  Request r = g.settle(g.link.send(Cmd::SdoRead, IdKind::Node, 5));
  checkEq<int>(t, e(r.error()), e(Error::LimitExceeded), "LimitExceeded");
}

void linkSdoSegmentOverflowIsBadReply(TestContext &t) {
  Rig g;
  Bytes reply = bytes({0x10, 0x05, 0xFF, 0x41, 0x21, 0x00, 0x02, 0x02, 0x00, 0x00, 0x00, 1, 2, 3});  // total = 2, данных 3
  g.dev.on(0x10, &replyBytes, &reply);
  Request r = g.settle(g.link.send(Cmd::SdoRead, IdKind::Node, 5));
  checkEq<int>(t, e(r.error()), e(Error::BadReply), "BadReply");
}

// --- PDO / EMCY: флаг «данных нет» ---------------------------------------

void linkPdoLastDataAndNoData(TestContext &t) {
  Rig g;
  Bytes empty = dataPayload(0x38, 0x0205, DataView(bytes({0xFF})));
  g.dev.on(0x38, &replyBytes, &empty);
  Request none = g.settle(g.link.send(Cmd::GetPdoLastData, IdKind::Cob, 0x0205));
  checkEq<int>(t, e(none.error()), e(Error::NoData), "NoData");
  check(t, none.data().empty(), "данных нет");

  Bytes full = dataPayload(0x38, 0x0205, DataView(bytes({0x01, 0xDE, 0xAD})));
  g.dev.on(0x38, &replyBytes, &full);
  Request r = g.settle(g.link.send(Cmd::GetPdoLastData, IdKind::Cob, 0x0205));
  check(t, r.ok(), "успех");
  check(t, r.data() == DataView(bytes({0xDE, 0xAD})), "флаг IsNew снят");
}

void linkEmcyLastAndNoData(TestContext &t) {
  Rig g;
  Bytes empty = bytes({0x1B, 0x05, 0x00, 0xFF});
  g.dev.on(0x1B, &replyBytes, &empty);
  Request none = g.settle(g.link.send(Cmd::ReadLastEmcy, IdKind::Node, 5));
  checkEq<int>(t, e(none.error()), e(Error::NoData), "NoData");

  Bytes full = bytes({0x1B, 0x05, 0x00, 0x01, 1, 2, 3, 4, 5, 6, 7, 8});
  g.dev.on(0x1B, &replyBytes, &full);
  Request r = g.settle(g.link.send(Cmd::ReadLastEmcy, IdKind::Node, 5));
  check(t, r.ok(), "успех");
  check(t, r.data() == DataView(bytes({1, 2, 3, 4, 5, 6, 7, 8})), "8 байт EMCY");
}

// --- события 0x40 ----------------------------------------------------------

void linkEventsAreParsed(TestContext &t) {
  Rig g;
  EventLog log;
  g.link.setEventSink(&collectEvent, &log);
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x40, 0x07})))));
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x20, 0x01, 2, 3, 4, 5, 6, 7, 8, 3})))));  // узел 1, 8 байт
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x10, 0x03, 0x02})))));
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x08, 0x00, 0x05, 0x60, 0x01})))));
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x04, 0x05, 0x00, 0x05, 0x60, 0x02, 0xAA})))));
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x02, 0x85, 0x03})))));
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x01, 0x05, 0x02, 0x03, 0xDE, 0xAD, 0xBE})))));
  const std::size_t n = g.link.poll();
  checkEq<std::size_t>(t, n, 7, "семь событий доставлено");
  checkEq<std::size_t>(t, log.events.size(), 7, "семь событий принято");
  if (log.events.size() == 7) {
    check(t, log.events[0].kind == EventKind::BootUp, "0: BootUp");
    checkEq<int>(t, log.events[0].node.value, 7, "0: узел 7");
    check(t, log.events[1].kind == EventKind::Emcy, "1: Emcy");
    checkEq<int>(t, log.events[1].node.value, 1, "1: узел 1");
    check(t, log.events[1].data == bytes({2, 3, 4, 5, 6, 7, 8, 3}), "1: 8 байт EMCY");
    check(t, log.events[2].kind == EventKind::NmtError, "2: NmtError");
    checkEq<int>(t, log.events[2].node.value, 3, "2: узел 3");
    checkEq<int>(t, log.events[2].mode, 2, "2: Heartbeat");
    check(t, log.events[3].kind == EventKind::SdoRead, "3: SdoRead");
    checkEq<int>(t, log.events[3].index, 0x6005, "3: индекс");
    checkEq<int>(t, log.events[3].sub, 1, "3: сабиндекс");
    check(t, log.events[4].kind == EventKind::SdoWrite, "4: SdoWrite");
    checkEq<int>(t, log.events[4].index, 0x6005, "4: индекс");
    checkEq<int>(t, log.events[4].sub, 2, "4: сабиндекс");
    check(t, log.events[4].data == bytes({0xAA}), "4: данные");
    check(t, log.events[5].kind == EventKind::RemotePdo, "5: RemotePdo");
    checkEq<int>(t, log.events[5].cobId.value, 0x0385, "5: COB-ID");
    check(t, log.events[6].kind == EventKind::RxPdo, "6: RxPdo");
    checkEq<int>(t, log.events[6].cobId.value, 0x0205, "6: COB-ID");
    check(t, log.events[6].data == bytes({0xDE, 0xAD, 0xBE}), "6: данные");
  }
}

void linkEventsCombinedMaskAndGarbageBetweenFrames(TestContext &t) {
  Rig g;
  EventLog log;
  g.link.setEventSink(&collectEvent, &log);
  // маска 0x60 = BootUp + EMCY, поля подряд; вокруг — мусор
  Bytes all = bytes({0x00, 0x0D});
  append(all, DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x60, 0x07, 0x02, 1, 2, 3, 4, 5, 6, 7, 8, 9})))));
  all.push_back(0x0A);
  g.port.feed(DataView(all));
  checkEq<std::size_t>(t, g.link.poll(), 2, "два события");
  checkEq<std::size_t>(t, log.events.size(), 2, "два события приняты");
  check(t, log.events.size() == 2 && log.events[1].kind == EventKind::Emcy && log.events[1].node.value == 2,
        "EMCY от узла 2");
}

// --- keep-alive ------------------------------------------------------------

// Трассировщик: считает обращения к линии, помнит первый записанный кадр.
class CountingTracer : public cpm::ITracer {
 public:
  std::size_t tx = 0;
  std::size_t rxBytes = 0;
  Bytes firstTx;

  void onFrame(bool outgoing, DataView bytes) override final {
    if (outgoing) {
      tx++;
      if (tx == 1) {
        static_cast<void>(assignView(firstTx, bytes));
      }
    } else {
      rxBytes += bytes.size();
    }
  }
};

void linkTracerSeesWire(TestContext &t) {
  Rig g;
  CountingTracer tracer;
  g.link.setTracer(&tracer);
  Request r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);  // команда + отмена
  checkEq<std::size_t>(t, tracer.tx, 2, "две записи: команда и кадр отмены");
  check(t, tracer.firstTx == bytes({0x3A, 0x02, 0x0F, 0x07}), "первый кадр — команда как есть");
  g.settle(r);
  check(t, tracer.rxBytes > 0, "прочитанные байты попали в трассировку");
  check(t, tracer.rxBytes == DataView(statusFrame(0x0F, 7, 0)).size(), "ровно кадр статуса");
  g.link.setTracer(nullptr);
  const std::size_t before = tracer.tx;
  static_cast<void>(g.link.writeRaw(DataView(bytes({0x3A, 0x01, 0x40}))));
  checkEq<std::size_t>(t, tracer.tx, before, "nullptr — трассировка выключена");
  r.release();
}

void linkKeepAlivePeriod(TestContext &t) {
  Rig g;
  g.link.setKeepAliveEnabled(true);
  g.clock.ms = 4;
  g.link.poll();
  g.dev.step();
  check(t, g.dev.raw.empty(), "период ещё не истёк");
  g.clock.ms = 5;
  g.link.poll();
  g.dev.step();
  checkEq<std::size_t>(t, g.dev.raw.size(), 1, "keep-alive отправлен");
  check(t, !g.dev.raw.empty() && g.dev.raw[0] == bytes({0x40}), ": 01 40");
  g.clock.ms = 9;
  g.link.poll();
  g.dev.step();
  checkEq<std::size_t>(t, g.dev.raw.size(), 1, "раньше периода — не отправляется");
  g.link.setKeepAliveEnabled(false);
  g.clock.ms = 20;
  g.link.poll();
  g.dev.step();
  checkEq<std::size_t>(t, g.dev.raw.size(), 1, "выключен — не отправляется");
}

void linkNextDueIn(TestContext &t) {
  Rig g;
  const long long never = cpm::milliseconds::max().count();
  checkEq<long long>(t, g.link.nextDueIn().count(), never, "ничего в полёте, keep-alive выключен — ждать нечего");
  Request r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  checkEq<long long>(t, g.link.nextDueIn().count(), 1000, "запрос в полёте — таймаут 1000 мс");
  g.clock.ms = 400;
  checkEq<long long>(t, g.link.nextDueIn().count(), 600, "через 400 мс осталось 600");
  g.link.setKeepAliveEnabled(true);
  checkEq<long long>(t, g.link.nextDueIn().count(), 5, "keep-alive ближе таймаута");
  g.clock.ms = 402;
  checkEq<long long>(t, g.link.nextDueIn().count(), 3, "keep-alive: осталось 3 мс");
  r.release();
  g.link.setKeepAliveEnabled(false);
  Request *manual = g.link.begin();
  check(t, manual != nullptr, "ручной запрос занят");
  checkEq<long long>(t, g.link.nextDueIn().count(), never, "ручной запрос без таймаута — ждать нечего");
  manual->release();
  g.clock.ms = 5000;  // все сроки прошли
  Request late = g.link.send(Cmd::NmtGetState, IdKind::Node, 8);
  g.link.setKeepAliveEnabled(true);
  g.clock.ms = 6100;
  checkEq<long long>(t, g.link.nextDueIn().count(), 0, "срок прошёл — пора сразу");
  late.release();
}

// --- отказы без слота ---------------------------------------------------------

void linkRejectsAreIndependent(TestContext &t) {
  Rig g;
  g.port.openFlag = false;
  Request closed = g.link.send(Cmd::SdoRead, IdKind::Node, 7);
  g.port.openFlag = true;
  Bytes big;
  for (std::size_t i = 0; i < cpm::kFramePayloadMax; i++) {
    big.push_back(0);
  }
  Request tooLong = g.link.send(Cmd::NmtGetState, IdKind::Node, 7, DataView(big));
  // раньше оба отказа ссылались на один общий объект: первый показывал ошибку второго
  check(t, closed.slot == nullptr && closed.ready() && !closed.ok(), "PortClosed: готов, без слота");
  checkEq<int>(t, e(closed.error()), e(Error::PortClosed), "первый отказ сохранил свою ошибку");
  checkEq<int>(t, static_cast<int>(closed.cmd()), static_cast<int>(Cmd::SdoRead), "и свою команду");
  checkEq<int>(t, e(tooLong.error()), e(Error::LimitExceeded), "второй отказ — своя ошибка");
  checkEq<int>(t, static_cast<int>(tooLong.cmd()), static_cast<int>(Cmd::NmtGetState), "и своя команда");
  closed.release();
  closed.release();  // без слота и повторно — ничего не делает
  checkEq<int>(t, e(closed.state()), e(Request::State::Failed), "после release() отказ остаётся Failed");
  check(t, closed.data().empty(), "данных нет");
  cpm::CobId cobId{0x77};
  check(t, !closed.get(cobId) && cobId.value == 0x77, "get() у отказа — false, out не тронут");
  Request copy = closed;  // копия разделяет состояние
  checkEq<int>(t, e(copy.error()), e(Error::PortClosed), "копия того же отказа");
}

// --- Request::get -----------------------------------------------------------

void linkGetParsesAndRejectsBadResults(TestContext &t) {
  Rig g;
  // положительный разбор: кадр данных NmtGetState {0x0F, node, x, state}
  Request r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  g.port.feed(DataView(dataFrame(0x0F, 7, DataView(bytes({0x05})))));
  g.link.poll();
  cpm::NmtState state = cpm::NmtState::Unknown;
  check(t, r.ok() && r.get(state), "состояние разобрано");
  checkEq<int>(t, static_cast<int>(state), static_cast<int>(cpm::NmtState::Operational), "Operational");
  r.release();

  // тело пустое — false, out не тронут
  Request empty = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  g.port.feed(DataView(dataFrame(0x0F, 7, DataView())));
  g.link.poll();
  state = cpm::NmtState::Operational;
  check(t, empty.ready(), "готов");
  check(t, !empty.get(state), "пустое тело — false");
  checkEq<int>(t, static_cast<int>(state), static_cast<int>(cpm::NmtState::Operational), "out не меняется");
  empty.release();

  // таймаут — false
  Request timedOut = g.link.send(Cmd::GetSyncId, IdKind::Node, 7);
  g.clock.ms = 2000;
  g.link.poll();
  cpm::CobId cobId{0x123};
  check(t, timedOut.ready(), "таймаут: готов");
  check(t, !timedOut.get(cobId), "таймаут — false");
  checkEq<int>(t, cobId.value, 0x123, "out не меняется");
  timedOut.release();

  // статус устройства != 0 — false
  Request failed = g.link.send(Cmd::GetSyncId, IdKind::Node, 7);
  g.port.feed(DataView(statusFrame(0x19, 7, 0x11)));
  g.link.poll();
  check(t, failed.ready() && !failed.get(cobId), "статус 0x11 — false");
  failed.release();

  // неотправленный запрос — false
  g.port.openFlag = false;
  Request closed = g.link.send(Cmd::GetSyncId, IdKind::Node, 7);
  check(t, closed.ready() && !closed.get(cobId), "PortClosed — false");
  g.port.openFlag = true;

  // описание PDO: cobId берётся из id запроса
  // заголовок {0x37, cob lo, cob hi, x}, затем PDONo=0x0100, Tx, TxType=0xFE, timer=100, 1 запись 0x60100208
  Bytes info = bytes({0x37, 0x01, 0x80, 0x00, 0x00, 0x01, 0x01, 0xFE, 0x64, 0x00, 0x01, 0x08, 0x02, 0x10, 0x60});
  g.port.feed(DataView(frameOf(DataView(info))));
  Request desc = g.link.send(Cmd::GetPdoMapInfo, IdKind::Cob, 0x8001);
  g.link.poll();
  cpm::PdoMapping mapping;
  check(t, desc.get(mapping), "описание PDO разобрано");
  checkEq<int>(t, mapping.cobId.value, 0x8001, "cobId — id запроса");
  checkEq<std::size_t>(t, mapping.entries.size(), 1, "одна запись mapping");
  check(t, mapping.entries.size() == 1 && mapping.entries[0] == 0x60100208u, "запись 0x60100208");
}

// --- пул, отказы, отмена ---------------------------------------------------

void linkPoolExhaustionAndRelease(TestContext &t) {
  FakePort port;
  FakeClock clock;
  Link link{port, clock};
  port.openFlag = true;
  Request first;
  for (std::size_t i = 0; i < cpm::kPoolSize; i++) {
    first = link.send(Cmd::NmtGetState, IdKind::Node, static_cast<std::uint16_t>(i + 1));
  }
  Request extra = link.send(Cmd::NmtGetState, IdKind::Node, 99);
  check(t, first.slot != nullptr && !first.ready(), "запросы пула в полёте");
  check(t, extra.ready(), "сверх ёмкости — сразу готов");
  checkEq<int>(t, e(extra.error()), e(Error::PoolExhausted), "PoolExhausted");
  first.release();  // Pending -> отменяется и освобождается
  checkEq<int>(t, e(first.state()), e(Request::State::Free), "дескриптор свободен");
  checkEq<std::size_t>(t, link.pendingCount(), cpm::kPoolSize - 1, "один освободился");
  Request d = link.send(Cmd::NmtGetState, IdKind::Node, 4);
  check(t, !d.ready(), "освободившийся дескриптор переиспользован");
}

void linkPortClosedAndSendFailure(TestContext &t) {
  FakePort port;
  FakeClock clock;
  Link link{port, clock};
  Request closed = link.send(Cmd::NmtGetState, IdKind::Node, 1);
  checkEq<int>(t, e(closed.error()), e(Error::PortClosed), "PortClosed");
  port.openFlag = true;
  port.failWrite = true;
  Request failed = link.send(Cmd::NmtGetState, IdKind::Node, 1);
  check(t, failed.ready(), "готов");
  checkEq<int>(t, e(failed.error()), e(Error::SendFailed), "SendFailed");
  checkEq<std::size_t>(t, link.pendingCount(), 0, "ничего в полёте");
}

void linkParamLimit(TestContext &t) {
  Rig g;
  Bytes big;
  for (std::size_t i = 0; i < 255; i++) {
    big.push_back(0);
  }
  Request r = g.link.send(Cmd::InstallPdoList, IdKind::Node, 7, DataView(big));
  check(t, r.ready(), "готов");
  checkEq<int>(t, e(r.error()), e(Error::LimitExceeded), "LimitExceeded");
}

void linkUserCancel(TestContext &t) {
  Rig g;
  g.dev.answer = false;
  Request r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  g.dev.step();
  checkEq<std::size_t>(t, g.dev.cancels.size(), 1, "отмена после команды");
  r.cancel();
  check(t, r.ready(), "готов");
  checkEq<int>(t, e(r.error()), e(Error::Cancelled), "Cancelled");
  g.dev.step();
  checkEq<std::size_t>(t, g.dev.cancels.size(), 2, "отмена пользователем — ещё один кадр");
}

struct SendProbe {
  Link *link = nullptr;
  Request second;
};

void onEventSend(const cpm::Event &, void *ctx) {
  SendProbe &p = *static_cast<SendProbe *>(ctx);
  p.second = p.link->send(Cmd::NmtGetState, IdKind::Node, 8);  // новый запрос из приёмника событий
}

void linkEventSinkMaySend(TestContext &t) {
  Rig g;
  SendProbe p;
  p.link = &g.link;
  g.link.setEventSink(&onEventSend, &p);
  g.port.feed(DataView(frameOf(DataView(bytes({0x40, 0x00, 0x00, 0x40, 0x07})))));  // BootUp узла 7
  g.link.poll();
  check(t, p.second.slot != nullptr, "из приёмника событий отправлен запрос");
  g.spin(3);
  check(t, p.second.slot != nullptr && p.second.ready() && p.second.ok(), "второй запрос завершён");
  if (p.second.slot != nullptr) {
    p.second.release();
  }
}

void linkManualRequestBeginComplete(TestContext &t) {
  Rig g;
  Request *m = g.link.begin();
  check(t, m != nullptr, "begin() занял дескриптор");
  if (m != nullptr) {
    check(t, !m->ready(), "Pending");
    g.clock.ms = 100000;  // таймаут на него не действует
    g.link.poll();
    check(t, !m->ready(), "таймаут не действует");
    g.link.complete(*m, Error::None, 0x33);
    check(t, m->ready(), "готов");
    checkEq<int>(t, e(m->error()), e(Error::None), "нет ошибки");
    checkEq<int>(t, m->status(), 0x33, "статус устройства передан как есть");
    g.link.complete(*m, Error::Timeout);  // повторно — игнорируется
    checkEq<int>(t, e(m->error()), e(Error::None), "повторный complete игнорируется");
    m->release();
  }
}

void linkFragmentedInput(TestContext &t) {
  Rig g;
  g.port.readChunk = 1;  // по байту за чтение
  Request r = g.link.send(Cmd::NmtGetState, IdKind::Node, 7);
  g.dev.answer = false;
  g.port.feed(DataView(dataFrame(0x0F, 7, DataView(bytes({127})))));
  g.spin(1);
  check(t, r.ready(), "готов");
  check(t, r.ok(), "успех");
  check(t, !r.data().empty() && r.data()[0] == 127, "данные собраны из побайтовых чтений");
}

const TestCase kCases[] = {
    {"link_send_builds_command_and_cancel_frames", &linkSendBuildsCommandAndCancelFrames},
    {"link_cob_class_frames_are_16bit", &linkCobClassFramesAre16Bit},
    {"link_cancel_frame_form_follows_class", &linkCancelFrameFormFollowsClass},
    {"link_no_cancel_frame_for_classes_without_one", &linkNoCancelFrameForClassesWithoutOne},
    {"link_option_cancel_after_send_off", &linkOptionCancelAfterSendOff},
    {"link_frame_builders", &linkFrameBuilders},
    {"link_reply_form_table", &linkReplyFormTable},
    {"link_status_ok_completes_request", &linkStatusOkCompletesRequest},
    {"link_device_status_is_returned", &linkDeviceStatusIsReturned},
    {"link_processing_status_keeps_waiting_and_cancels", &linkProcessingStatusKeepsWaitingAndCancels},
    {"link_timeout", &linkTimeout},
    {"link_request_outcomes", &linkRequestOutcomes},
    {"link_matches_concurrent_requests_by_id", &linkMatchesConcurrentRequestsById},
    {"link_unmatched_reply_is_dropped", &linkUnmatchedReplyIsDropped},
    {"link_single_request_matches_any_id", &linkSingleRequestMatchesAnyId},
    {"link_cob_data_frame_has_4byte_header", &linkCobDataFrameHas4ByteHeader},
    {"link_short_reply_is_bad_reply", &linkShortReplyIsBadReply},
    {"link_sdo_read_trims_header", &linkSdoReadTrimsHeader},
    {"link_sdo_abort", &linkSdoAbort},
    {"link_sdo_write_ack_and_abort", &linkSdoWriteAckAndAbort},
    {"link_sdo_segmented_read", &linkSdoSegmentedRead},
    {"link_sdo_segmented_limit", &linkSdoSegmentedLimit},
    {"link_sdo_segment_overflow_is_bad_reply", &linkSdoSegmentOverflowIsBadReply},
    {"link_pdo_last_data_and_no_data", &linkPdoLastDataAndNoData},
    {"link_emcy_last_and_no_data", &linkEmcyLastAndNoData},
    {"link_events_are_parsed", &linkEventsAreParsed},
    {"link_events_combined_mask_and_garbage_between_frames", &linkEventsCombinedMaskAndGarbageBetweenFrames},
    {"link_keep_alive_period", &linkKeepAlivePeriod},
    {"link_tracer_sees_wire", &linkTracerSeesWire},
    {"link_next_due_in", &linkNextDueIn},
    {"link_rejects_are_independent", &linkRejectsAreIndependent},
    {"link_get_parses_and_rejects_bad_results", &linkGetParsesAndRejectsBadResults},
    {"link_pool_exhaustion_and_release", &linkPoolExhaustionAndRelease},
    {"link_port_closed_and_send_failure", &linkPortClosedAndSendFailure},
    {"link_param_limit", &linkParamLimit},
    {"link_user_cancel", &linkUserCancel},
    {"link_event_sink_may_send", &linkEventSinkMaySend},
    {"link_manual_request_begin_complete", &linkManualRequestBeginComplete},
    {"link_fragmented_input", &linkFragmentedInput},
};

}  // namespace

namespace cpm {
namespace test {
TestSuite linkSuite() {
  return TestSuite{kCases, sizeof(kCases) / sizeof(kCases[0])};
}
}  // namespace test
}  // namespace cpm
