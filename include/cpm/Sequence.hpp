#ifndef CPM_SEQUENCE_HPP
#define CPM_SEQUENCE_HPP

//=========================================================================//
// СОСТАВНАЯ ОПЕРАЦИЯ (УРОВЕНЬ 3)                                           //
//=========================================================================//
// Цепочка команд, которая для пользователя выглядит одним запросом: пока
// идёт — handle в состоянии Pending, по завершении — тот же результат, что у
// обычного запроса (ошибка и статус последнего шага либо Error::None).
//
// Базовый класс ведёт учёт: подзапрос в полёте, оценка его результата,
// завершение handle. Наследник задаёт только шаги (next()). Двигается из
// poll() владельца — отдельных потоков нет.
//
//   class MySequence : public Sequence {
//     bool next(Step &step) override { ... step.request = master.addNode(...); step.hasRequest = true; return true; }
//   };

#include <cstdint>

#include "cpm/Error.hpp"
#include "cpm/Link.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Sequence {
 public:
  // Результат next(): request — команда шага, hasRequest = false — шаг без
  // команды (next() будет вызван снова). Готовый запрос с ошибкой (пул занят,
  // мастер не запущен) завершает цепочку с этой ошибкой.
  struct Step {
    Request request;
    bool hasRequest = false;
  };

  explicit Sequence(Link &link);

  virtual ~Sequence() = default;

  Sequence(const Sequence &) = delete;
  Sequence &operator=(const Sequence &) = delete;
  Sequence(Sequence &&) = delete;
  Sequence &operator=(Sequence &&) = delete;

  bool active() const {
    return running;
  }

  // Занять у канала ручной запрос — handle цепочки. nullptr — пул занят или
  // цепочка уже идёт.
  Request *open();

  // Завершить цепочку (из next()): handle получает ошибку и статус устройства.
  void finish(Error error, std::uint8_t status = 0);

  // Прервать без уведомления — когда запросы канала уже завершены извне
  // (Link::abortAll). Статус узла после этого не определён.
  void abort();

  // Подзапрос в полёте (slot == nullptr — подзапроса нет).
  const Request &current() const {
    return sub;
  }

  // Продвинуть цепочку: оценить готовый подзапрос, затем выполнять шаги, пока
  // один из них не отправит команду. Вызывать из poll() владельца.
  void step();

 protected:
  // Очередной шаг. true — step.request становится подзапросом; false —
  // цепочка завершена (finish() уже вызван).
  virtual bool next(Step &step) = 0;

 private:
  Link &channel;
  Request *handle = nullptr;  // запрос, возвращённый open()
  Request sub;                // текущая команда цепочки (slot == nullptr — нет)
  bool running = false;
};

}  // namespace cpm

#endif  // CPM_SEQUENCE_HPP
