#ifndef CPM_REQUEST_HPP
#define CPM_REQUEST_HPP

//=========================================================================//
// ЗАПРОС (УРОВЕНЬ 2)                                                       //
//=========================================================================//
// Дескриптор одного обмена «команда -> ответ». Заменяет записи ожидания
// оригинала (ReqRec + таблицы ReqTable) и коды CPM_Wait / CPM_Processing:
// состояние запроса читается здесь, а не повторным вызовом функции API.
//
// Жизненный цикл: Link::send() занимает свободный дескриптор из пула ->
// Pending -> Done (ошибка и статус — поля) -> release() возвращает в пул.
// Ссылка на Request действительна до release(); дескрипторы в пуле не
// перемещаются в памяти, пока жив Link.

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "cpm/Error.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Link;

class Request {
 public:
  enum class State {
    Free,
    Pending,
    Done
  };

  // Вызывается один раз из poll() при переходе в Done. Внутри допустимо
  // отправлять новые запросы; вызывать poll() из колбэка не нужно (он и так
  // внутри poll) — повторный вход игнорируется.
  using Completion = std::function<void(Request &)>;

  Request() = default;
  Request(const Request &) = delete;
  Request &operator=(const Request &) = delete;

  State state() const {
    return state_;
  }
  bool ready() const {
    return state_ != State::Pending;
  }
  // Ответ получен, библиотечных ошибок нет и устройство вернуло статус 0.
  bool ok() const {
    return state_ == State::Done && error_ == Error::None && status_ == 0;
  }
  Error error() const {
    return error_;
  }
  // Байт статуса устройства (0 = успех); имеет смысл при error() == Error::None.
  uint8_t status() const {
    return status_;
  }
  Cmd cmd() const {
    return cmd_;
  }

  // Данные ответа. Для большинства команд — тело после заголовка кадра;
  // для SDO-чтения — данные объекта без флага/индекса (см. SdoObject).
  // При SDO-abort здесь 4 байта кода abort.
  const Bytes &data() const {
    return data_;
  }

  void setCompletion(Completion fn);

  // Отменить: послать кадр отмены (если у класса он есть) и завершить с
  // Error::Cancelled. Готовый запрос не меняет.
  void cancel();

  // Вернуть дескриптор в пул. После этого ссылка недействительна.
  void release();

 private:
  friend class Link;

  Link *link_ = nullptr;
  State state_ = State::Free;
  Error error_ = Error::None;
  uint8_t status_ = 0;
  Cmd cmd_ = Cmd::Shutdown;
  uint16_t id_ = 0;
  IdKind idKind_ = IdKind::None;
  uint32_t sentAtMs_ = 0;
  Bytes data_;           // ответ или накопленные сегменты
  uint32_t total_ = 0;   // ожидаемый размер сегментированного ответа
  bool manual_ = false;  // создан begin(): без таймаута, ответы не сопоставляются
  Completion completion_;
};

}  // namespace cpm

#endif  // CPM_REQUEST_HPP
