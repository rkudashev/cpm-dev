//=========================================================================//
// СОСТАВНАЯ ОПЕРАЦИЯ (реализация)                                           //
//=========================================================================//
// step() — единственное место, где движется цепочка: подзапрос готов и
// успешен — освободить его и спросить у next() следующий шаг; не успешен —
// завершить handle тем же результатом.

#include "cpm/Sequence.hpp"

namespace cpm {

Sequence::Sequence(Link &link) : channel(link) {
}

Request *Sequence::open() {
  Request *result = nullptr;
  if (!running) {
    result = channel.begin();
    if (result != nullptr) {
      handle = result;
      sub = Request{};
      running = true;
    }
  }
  return result;
}

void Sequence::finish(Error error, std::uint8_t status) {
  if (running) {
    // Снять активность до complete(): пользователь может запустить новую цепочку.
    running = false;
    channel.complete(*handle, error, status);
  }
}

void Sequence::abort() {
  running = false;
  sub = Request{};
}

void Sequence::step() {
  bool looping = true;
  while (looping && running) {
    // Оценить завершённый подзапрос.
    if (sub.slot != nullptr) {
      if (!sub.ready()) {
        looping = false;  // ждём ответ устройства
      } else {
        const bool ok = sub.ok();
        const Error err = sub.error();
        const std::uint8_t st = sub.status();
        sub.release();
        sub = Request{};
        if (!ok) {
          finish(err, st);
          looping = false;
        }
      }
    }

    // Выполнять шаги, пока один из них не отправит команду.
    if (looping && running) {
      Step nextStep;
      if (!next(nextStep)) {
        looping = false;  // цепочка завершена
      } else if (nextStep.hasRequest) {
        sub = nextStep.request;
      }
    }
  }
}

}  // namespace cpm
