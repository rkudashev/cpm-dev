#ifndef CPM_SEQUENCE_HPP
#define CPM_SEQUENCE_HPP

/// @file cpm/Sequence.hpp
/// @brief Составная операция.
///
/// Цепочка команд, которая для пользователя выглядит одним запросом: пока
/// идёт — handle в состоянии Pending, по завершении — тот же результат, что у
/// обычного запроса (ошибка и статус последнего шага либо Error::None).
///
/// Базовый класс ведёт учёт: подзапрос в полёте, оценка его результата,
/// завершение handle. Наследник задаёт только шаги (next()). Двигается из
/// poll() владельца — отдельных потоков нет.
///
/// @code{.cpp}
/// class MySequence : public cpm::Sequence {
///  protected:
///   bool next(Step &step) override {
///     step.request = master.addNode(node);
///     step.hasRequest = true;
///     return true;
///   }
/// };
/// @endcode

#include <cstdint>

#include "cpm/Error.hpp"
#include "cpm/Link.hpp"
#include "cpm/Types.hpp"

namespace cpm {

/// Цепочка команд как одна составная операция.
class Sequence {
 public:
  /// Результат next().
  struct Step {
    Request request;          ///< Команда шага.
    bool hasRequest = false;  ///< false — шаг без команды (next() будет вызван снова).
  };

  /// Готовый запрос с ошибкой (пул занят, мастер не запущен) завершает цепочку
  /// с этой ошибкой.

  explicit Sequence(Link &link);

  virtual ~Sequence() = default;

  Sequence(const Sequence &) = delete;
  Sequence &operator=(const Sequence &) = delete;
  Sequence(Sequence &&) = delete;
  Sequence &operator=(Sequence &&) = delete;

  /// Цепочка идёт (handle не завершён).
  bool active() const {
    return running;
  }

  /// @brief Занять у канала ручной запрос — handle цепочки.
  /// @return Указатель на запрос в пуле; nullptr — пул занят или цепочка уже идёт.
  Request *open();

  /// @brief Завершить цепочку (из next()).
  /// handle получает ошибку error и статус устройства status.
  void finish(Error error, std::uint8_t status = 0);

  /// @brief Прервать без уведомления — когда запросы канала уже завершены
  /// извне (Link::abortAll).
  void abort();

  /// Подзапрос в полёте (slot == nullptr — подзапроса нет).
  const Request &current() const {
    return sub;
  }

  /// @brief Продвинуть цепочку: оценить готовый подзапрос, затем выполнять
  /// шаги, пока один из них не отправит команду. Вызывать из poll() владельца.
  void step();

 protected:
  /// @brief Очередной шаг.
  ///
  /// Установить step.request и step.hasRequest = true, если шаг отправляет
  /// команду. Для завершения вызвать finish() и вернуть false.
  /// @return true — step.request становится подзапросом; false — цепочка завершена.
  virtual bool next(Step &step) = 0;

 private:
  Link &channel;
  Request *handle = nullptr;  // запрос, возвращённый open()
  Request sub;                // текущая команда цепочки (slot == nullptr — нет)
  bool running = false;
};

}  // namespace cpm

#endif  // CPM_SEQUENCE_HPP
