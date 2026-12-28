//=========================================================================//
// СБОРЩИК КАДРОВ (реализация)                                               //
//=========================================================================//
// Аккумулятор держит байты от последнего ':' до конца данных. Полный кадр
// вырезается, остаток переносится в начало.

#include "cpm/FrameReader.hpp"

#include <algorithm>
#include <utility>

namespace cpm {

FrameReader::FrameReader(FrameHandler handler) : handler_(std::move(handler)) {
  acc_.reserve(512);
}

void FrameReader::feed(const uint8_t *data, size_t n) {
  if (n == 0)
    return;
  acc_.insert(acc_.end(), data, data + n);

  size_t start = 0;
  while (true) {
    // Мусор до ':' пропускается.
    size_t mark = start;
    while (mark < acc_.size() && acc_[mark] != 0x3A)
      mark++;
    if (mark >= acc_.size()) {
      start = acc_.size();
      break;
    }
    if (acc_.size() - mark < 2) {  // LEN ещё не приехал
      start = mark;
      break;
    }
    const size_t need = 2 + acc_[mark + 1];
    if (acc_.size() - mark < need) {  // кадр не целиком
      start = mark;
      break;
    }
    handler_(acc_[mark + 1], acc_.data() + mark + 2);
    start = mark + need;
  }

  if (start > 0)
    acc_.erase(acc_.begin(), acc_.begin() + static_cast<std::ptrdiff_t>(start));
}

void FrameReader::reset() {
  acc_.clear();
}

}  // namespace cpm
