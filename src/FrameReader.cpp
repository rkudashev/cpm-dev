//=========================================================================//
// СБОРЩИК КАДРОВ (реализация)                                               //
//=========================================================================//
// Побайтовый автомат: вне кадра ищется ':', внутри кадра байты копятся в
// накопитель, пока не наберётся 2 + LEN. Всё, что между кадрами, — мусор.

#include "cpm/FrameReader.hpp"

namespace cpm {

namespace {

constexpr std::uint8_t kFrameMark = 0x3A;
constexpr std::size_t kLenOffset = 1;
constexpr std::size_t kPayloadOffset = 2;

}  // namespace

FrameReader::FrameReader(FrameHandler frameHandler, void *handlerCtx) : handler(frameHandler), ctx(handlerCtx) {
}

void FrameReader::emitFrame() {
  const std::size_t len = static_cast<std::size_t>(acc[kLenOffset]);
  handler(DataView(acc).slice(kPayloadOffset, len), ctx);
}

void FrameReader::feed(DataView data) {
  for (std::size_t i = 0; i < data.size(); i++) {
    if (accLen == 0) {
      if (data[i] == kFrameMark) {
        acc[0] = kFrameMark;
        accLen = 1;
      }
    } else {
      acc[accLen] = data[i];
      accLen++;
      if (accLen >= kPayloadOffset && accLen == kPayloadOffset + static_cast<std::size_t>(acc[kLenOffset])) {
        emitFrame();
        accLen = 0;
      } else if (accLen >= acc.size()) {
        accLen = 0;  // максимальный кадр не собрался — это был мусор без ':'
      }
    }
  }
}

void FrameReader::reset() {
  accLen = 0;
}

}  // namespace cpm
