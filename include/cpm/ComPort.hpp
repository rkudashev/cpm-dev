#ifndef CPM_COMPORT_HPP
#define CPM_COMPORT_HPP

//=========================================================================//
// ПОСЛЕДОВАТЕЛЬНЫЙ ПОРТ: WIN32 COMM API / termios                          //
//=========================================================================//
// Скорость USB-CDC всегда 921600 (как у оригинальной DLL); скорость CAN-шины
// — отдельный параметр Cmd::InitMaster.

#include "cpm/ComPortNative.hpp"
#include "cpm/ISerialPort.hpp"

namespace cpm {

class ComPort : public ISerialPort {
 public:
  ComPort() = default;
  ~ComPort() override;

  ComPort(const ComPort &) = delete;
  ComPort &operator=(const ComPort &) = delete;

  Error open(const char *name, std::uint32_t baud) override final;
  void close() override final;
  bool isOpen() const override final;
  bool write(DataView data) override final;
  std::size_t read(std::uint8_t *dst, std::size_t cap) override final;

 private:
  void closeHandle();  // невиртуальный: вызывается и из деструктора

  ComPortNative native;
};

}  // namespace cpm

#endif  // CPM_COMPORT_HPP
