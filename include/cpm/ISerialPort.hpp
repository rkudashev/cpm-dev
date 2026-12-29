#ifndef CPM_ISERIALPORT_HPP
#define CPM_ISERIALPORT_HPP

//=========================================================================//
// ТРАНСПОРТ (УРОВЕНЬ 1)                                                    //
//=========================================================================//
// Интерфейс последовательного порта. Библиотека работает только с ним, поэтому
// в тестах подставляется FakePort с записанным трафиком. Реализации:
// ComPort (src/platform/win, src/platform/linux).

#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Error.hpp"
#include "cpm/Config.hpp"

namespace cpm {

class ISerialPort {
 public:
  ISerialPort() = default;
  virtual ~ISerialPort() = default;

  ISerialPort(const ISerialPort &) = delete;
  ISerialPort &operator=(const ISerialPort &) = delete;

  // Открыть порт: имя устройства ("COM5" на Windows, "/dev/ttyUSB0" на Linux,
  // строка с завершающим нулом не длиннее kPortNameMax) и скорость в бит/с.
  // Порт настраивается как 8N1 без управления потоком.
  virtual Error open(const char *name, std::uint32_t baud) = 0;

  // Закрыть порт. Допустимо для неоткрытого порта.
  virtual void close() = 0;

  virtual bool isOpen() const = 0;

  // Записать буфер целиком. false — ошибка записи (включая частичную).
  virtual bool write(DataView data) = 0;

  // Прочитать до cap байт в dst. Возврат — число прочитанных; 0 — данных нет.
  // Вызов не блокирует. dst — буфер ёмкостью не меньше cap (транспортный
  // интерфейс в духе read(2)).
  virtual std::size_t read(std::uint8_t *dst, std::size_t cap) = 0;
};

}  // namespace cpm

#endif  // CPM_ISERIALPORT_HPP
