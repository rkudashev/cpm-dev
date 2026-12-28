#ifndef CPM_SERIALPORT_HPP
#define CPM_SERIALPORT_HPP

//=========================================================================//
// ТРАНСПОРТ (УРОВЕНЬ 1)                                                    //
//=========================================================================//
// Интерфейс последовательного порта. Библиотека работает только с ним, поэтому
// в тестах подставляется FakePort с записанным трафиком. Реализации:
// ComPort (src/platform/win, src/platform/linux).

#include <cstddef>
#include <cstdint>
#include <string>

#include "cpm/Error.hpp"

namespace cpm {

class SerialPort {
 public:
  SerialPort() = default;
  virtual ~SerialPort() = default;

  SerialPort(const SerialPort &) = delete;
  SerialPort &operator=(const SerialPort &) = delete;

  // Открыть порт: имя устройства ("COM5" на Windows, "/dev/ttyUSB0" на Linux)
  // и скорость в бит/с. Порт настраивается как 8N1 без управления потоком.
  virtual Error open(const std::string &name, uint32_t baud) = 0;

  // Закрыть порт. Допустимо для неоткрытого порта.
  virtual void close() = 0;

  virtual bool isOpen() const = 0;

  // Записать буфер целиком. false — ошибка записи (включая частичную).
  virtual bool write(const uint8_t *data, size_t len) = 0;

  // Прочитать до cap байт. Возврат — число прочитанных; 0 — данных нет.
  // Вызов не блокирует.
  virtual size_t read(uint8_t *dst, size_t cap) = 0;
};

}  // namespace cpm

#endif  // CPM_SERIALPORT_HPP
