#ifndef CPM_ISERIALPORT_HPP
#define CPM_ISERIALPORT_HPP

/// @file cpm/ISerialPort.hpp
/// @brief Транспорт.
///
/// Интерфейс последовательного порта. Библиотека работает только с ним, поэтому
/// в тестах подставляется FakePort с записанным трафиком. Реализации:
/// ComPort (src/platform/win, src/platform/linux).
#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Error.hpp"
#include "cpm/Config.hpp"

namespace cpm {

/// Интерфейс последовательного порта.
class ISerialPort {
 public:
  ISerialPort() = default;
  virtual ~ISerialPort() = default;

  ISerialPort(const ISerialPort &) = delete;
  ISerialPort &operator=(const ISerialPort &) = delete;

  /// @brief Открыть порт; настраивается как 8N1 без управления потоком.
  /// @param name Имя устройства ("COM5" на Windows, "/dev/ttyUSB0" на Linux),
  ///            строка с завершающим нулом не длиннее kPortNameMax.
  /// @param baud Скорость, бит/с.
  /// @return Error::OpenFailed — порт не найден или не настроен.
  virtual Error open(const char *name, std::uint32_t baud) = 0;

  /// Закрыть порт. Допустимо для неоткрытого порта.
  virtual void close() = 0;

  /// Порт открыт?
  virtual bool isOpen() const = 0;

  /// Записать буфер целиком.
  /// @return false — ошибка записи (включая частичную).
  virtual bool write(DataView data) = 0;

  /// @brief Прочитать до cap байт; вызов не блокирует.
  /// @param[out] dst Буфер ёмкостью не меньше cap.
  /// @param cap    Ёмкость буфера.
  /// @return Число прочитанных байт; 0 — данных нет.
  virtual std::size_t read(std::uint8_t *dst, std::size_t cap) = 0;
};

}  // namespace cpm

#endif  // CPM_ISERIALPORT_HPP
