#ifndef CPM_COMPORT_HPP
#define CPM_COMPORT_HPP

//=========================================================================//
// ПОСЛЕДОВАТЕЛЬНЫЙ ПОРТ: WIN32 COMM API / termios                          //
//=========================================================================//
// Скорость USB-CDC всегда 921600 (как у оригинальной DLL); скорость CAN-шины
// — отдельный параметр Cmd::InitMaster.

#include <string>

#include "cpm/SerialPort.hpp"

namespace cpm {

class ComPort : public SerialPort {
 public:
  ComPort();
  ~ComPort() override;

  ComPort(const ComPort &) = delete;
  ComPort &operator=(const ComPort &) = delete;

  Error open(const std::string &name, uint32_t baud) override;
  void close() override;
  bool isOpen() const override;
  bool write(const uint8_t *data, size_t len) override;
  size_t read(uint8_t *dst, size_t cap) override;

 private:
  void closeHandle();  // невиртуальный: вызывается и из деструктора

  class Impl;
  Impl *impl;
};

}  // namespace cpm

#endif  // CPM_COMPORT_HPP
