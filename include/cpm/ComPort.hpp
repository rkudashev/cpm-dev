#ifndef CPM_COMPORT_HPP
#define CPM_COMPORT_HPP

/// @file cpm/ComPort.hpp
/// @brief Последовательный порт: Win32 Comm API / termios.
///
/// Скорость USB-CDC всегда 921600 (как у оригинальной DLL); скорость CAN-шины
/// — отдельный параметр Cmd::InitMaster.
#include "cpm/ComPortNative.hpp"
#include "cpm/ISerialPort.hpp"

namespace cpm {

/// Реализация ISerialPort для Windows (Win32 Comm API) и Linux (termios).
class ComPort : public ISerialPort {
 public:
  ComPort() = default;
  /// Закрывает порт, если он был открыт.
  ~ComPort() override;

  ComPort(const ComPort &) = delete;
  ComPort &operator=(const ComPort &) = delete;

  /// @copydoc ISerialPort::open(const char *, std::uint32_t)
  Error open(const char *name, std::uint32_t baud) override final;
  /// @copydoc ISerialPort::close()
  void close() override final;
  /// @copydoc ISerialPort::isOpen() const
  bool isOpen() const override final;
  /// @copydoc ISerialPort::write(DataView)
  bool write(DataView data) override final;
  /// @copydoc ISerialPort::read(std::uint8_t *, std::size_t)
  std::size_t read(std::uint8_t *dst, std::size_t cap) override final;

 private:
  void closeHandle();  // невиртуальный: вызывается и из деструктора

  ComPortNative native;
};

}  // namespace cpm

#endif  // CPM_COMPORT_HPP
