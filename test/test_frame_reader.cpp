//=========================================================================//
// ТЕСТЫ: сборщик кадров                                                     //
//=========================================================================//

#include "cpm/Buffer.hpp"
#include "cpm/FrameReader.hpp"

#include "FakePort.hpp"
#include "test_framework.hpp"

using cpm::Bytes;
using cpm::DataView;
using cpm::FrameReader;
using cpm::test::FrameLog;
using cpm::test::TestCase;
using cpm::test::TestContext;
using namespace cpm::test;

namespace {

void frameReaderSingleFrame(TestContext &t) {
  FrameLog log;
  FrameReader r{&collectFrame, &log};
  const Bytes f = frameOf(DataView(bytes({0x82, 0x00, 0x00, 0x00})));
  r.feed(DataView(f));
  checkEq<std::size_t>(t, log.frames.size(), 1, "один кадр");
  check(t, log.frames[0] == bytes({0x82, 0x00, 0x00, 0x00}), "полезная нагрузка передана как есть");
}

void frameReaderSplitAcrossFeeds(TestContext &t) {
  FrameLog log;
  FrameReader r{&collectFrame, &log};
  Bytes all = frameOf(DataView(bytes({1, 2, 3})));
  append(all, DataView(frameOf(DataView(bytes({4, 5, 6})))));
  for (std::size_t i = 0; i < all.size(); i++) {  // по одному байту
    r.feed(DataView(all).slice(i, 1));
  }
  checkEq<std::size_t>(t, log.frames.size(), 2, "два кадра");
  check(t, log.frames[0] == bytes({1, 2, 3}), "первый кадр");
  check(t, log.frames[1] == bytes({4, 5, 6}), "второй кадр");
}

void frameReaderSkipsGarbage(TestContext &t) {
  FrameLog log;
  FrameReader r{&collectFrame, &log};
  Bytes all = bytes({0x21, 0x30, 0x30, 0x37, 0x0D, 0x0A});  // остаток рукопожатия "!007565CPM\r\n" без начала
  append(all, DataView(frameOf(DataView(bytes({9, 9})))));
  r.feed(DataView(all));
  checkEq<std::size_t>(t, log.frames.size(), 1, "мусор пропущен");
  check(t, log.frames[0] == bytes({9, 9}), "кадр после мусора");
}

void frameReaderMaxLenAndReset(TestContext &t) {
  FrameLog log;
  FrameReader r{&collectFrame, &log};
  Bytes big;
  for (std::size_t i = 0; i < 255; i++) {
    big.push_back(0xAB);
  }
  const Bytes f = frameOf(DataView(big));
  r.feed(DataView(f).slice(0, 10));  // неполный кадр
  check(t, log.frames.empty(), "неполный кадр не выдан");
  r.reset();                                     // выбросить накопленное
  r.feed(DataView(f).slice(10, f.size() - 10));  // остаток без ':' — мусор, кадра нет
  check(t, log.frames.empty(), "после reset остаток — мусор");
  r.feed(DataView(f));
  checkEq<std::size_t>(t, log.frames.size(), 1, "кадр LEN 255 собран");
  check(t, !log.frames.empty() && log.frames[0] == big, "полезная нагрузка LEN 255");
}

const TestCase kCases[] = {
    {"frame_reader_single_frame", &frameReaderSingleFrame},
    {"frame_reader_split_across_feeds", &frameReaderSplitAcrossFeeds},
    {"frame_reader_skips_garbage", &frameReaderSkipsGarbage},
    {"frame_reader_max_len_and_reset", &frameReaderMaxLenAndReset},
};

}  // namespace

namespace cpm {
namespace test {
TestSuite frameReaderSuite() {
  return TestSuite{kCases, sizeof(kCases) / sizeof(kCases[0])};
}
}  // namespace test
}  // namespace cpm
