//=========================================================================//
// СБОРЩИК КАДРОВ (реализация)                                               //
//=========================================================================//
// Побайтовый автомат: вне кадра ищется ':', внутри кадра байты копятся в
// накопитель, пока не наберётся 2 + LEN. Всё, что между кадрами, — мусор.

#include "cpm/FrameReader.hpp"

namespace cpm {

FrameReader::FrameReader(FrameHandler frameHandler, void *handlerCtx) : handler(frameHandler), ctx(handlerCtx) {
}

void FrameReader::emitFrame() {
  const std::size_t len = static_cast<std::size_t>(acc[Frame::kLengthOffset]);
  handler(DataView(acc).slice(Frame::kPayloadOffset, len), ctx);
}

void FrameReader::feed(DataView data) {
  for (std::size_t i = 0; i < data.size(); i++) {
    if (accLen == 0) {
      if (data[i] == Frame::kMark) {
        acc[0] = Frame::kMark;
        accLen = 1;
      }
    } else {
      acc[accLen] = data[i];
      accLen++;
      if (accLen >= Frame::kPayloadOffset &&
          accLen == Frame::kPayloadOffset + static_cast<std::size_t>(acc[Frame::kLengthOffset])) {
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
