#ifndef CPM_ERROR_HPP
#define CPM_ERROR_HPP

//=========================================================================//
// ОШИБКИ БИБЛИОТЕКИ                                                        //
//=========================================================================//
// Классификация исходов запроса. Байт статуса устройства — отдельно
// (Request::status()); здесь только то, что порождает сама библиотека.

#include <cstdint>

namespace cpm {

enum class Error : uint8_t {
  None = 0,         // запрос завершён ответом устройства
  Timeout,          // устройство не ответило за LinkOptions::timeout
  SendFailed,       // запись в порт не удалась
  PortClosed,       // порт не открыт
  OpenFailed,       // порт не удалось открыть или настроить
  Cancelled,        // запрос отменён вызовом Request::cancel()
  PoolExhausted,    // все дескрипторы запросов заняты (release() не вызван)
  Busy,             // configureFromEds уже идёт или нет буфера сегментированного SDO
  HandshakeFailed,  // устройство не ответило "!007565CPM" на "$00M"
  NotStarted,       // команда отправлена до успешного Master::start()
  InvalidArgument,  // значение вне допустимого диапазона
  Aborted,          // устройство вернуло SDO-abort (код — в Request::data())
  NoData,           // запрошенных данных ещё нет (PDO 0x38 / EMCY 0x1B: флаг 0xFF)
  BadReply,         // ответ не разбирается (короткий кадр, неверный формат)
  LimitExceeded     // размер данных больше лимита кадра протокола
};

// Краткое имя кода (для логов и тестов).
const char *toString(Error e);

}  // namespace cpm

#endif  // CPM_ERROR_HPP
