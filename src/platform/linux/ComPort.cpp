//=========================================================================//
// ПОСЛЕДОВАТЕЛЬНЫЙ ПОРТ — LINUX (termios)                                  //
//=========================================================================//
// Имя порта — путь устройства ("/dev/ttyUSB0", "/dev/ttyACM0"). Чистое
// число N маппится в /dev/ttyS(N-1) — как нумерация COM-портов оригинальной
// DLL. 8N1, raw, без управления потоком; read() не блокирует (O_NONBLOCK,
// VMIN = VTIME = 0). Write-таймаута в termios нет — частичная запись
// дозывается циклом.

#include "cpm/ComPort.hpp"

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

namespace cpm {

namespace {

speed_t baudConstant(uint32_t baud) {
  switch (baud) {
    case 9600:
      return B9600;
    case 19200:
      return B19200;
    case 38400:
      return B38400;
    case 57600:
      return B57600;
    case 115200:
      return B115200;
    case 230400:
      return B230400;
    case 460800:
      return B460800;
    case 921600:
      return B921600;
    default:
      return 0;  // скорость вне таблицы
  }
}

}  // namespace

class ComPort::Impl {
 public:
  int fd = -1;
};

ComPort::ComPort() : impl(new Impl) {
}

ComPort::~ComPort() {
  closeHandle();
  delete impl;
}

Error ComPort::open(const std::string &name, uint32_t baud) {
  close();
  const speed_t speed = baudConstant(baud);
  if (name.empty() || speed == 0)
    return Error::OpenFailed;

  bool numeric =
      !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
  const std::string path = numeric ? "/dev/ttyS" + std::to_string(std::stoul(name) - 1) : name;

  const int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (fd < 0)
    return Error::OpenFailed;

  struct termios tio;
  std::memset(&tio, 0, sizeof(tio));
  if (tcgetattr(fd, &tio) != 0) {
    ::close(fd);
    return Error::OpenFailed;
  }
  cfmakeraw(&tio);
  cfsetispeed(&tio, speed);
  cfsetospeed(&tio, speed);
  tio.c_cflag |= CLOCAL | CREAD;
  tio.c_cc[VMIN] = 0;
  tio.c_cc[VTIME] = 0;
  if (tcsetattr(fd, TCSANOW, &tio) != 0) {
    ::close(fd);
    return Error::OpenFailed;
  }
  tcflush(fd, TCIOFLUSH);  // остатки прошлой сессии — не в сборщик кадров

  impl->fd = fd;
  return Error::None;
}

void ComPort::closeHandle() {
  if (impl->fd >= 0) {
    ::close(impl->fd);
    impl->fd = -1;
  }
}

void ComPort::close() {
  closeHandle();
}

bool ComPort::isOpen() const {
  return impl->fd >= 0;
}

bool ComPort::write(const uint8_t *data, size_t len) {
  size_t done = 0;
  while (done < len) {
    const ssize_t n = ::write(impl->fd, data + done, len - done);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return false;
    }
    if (n == 0)
      return false;
    done += static_cast<size_t>(n);
  }
  return true;
}

size_t ComPort::read(uint8_t *dst, size_t cap) {
  const ssize_t n = ::read(impl->fd, dst, cap);
  return n > 0 ? static_cast<size_t>(n) : 0;  // EAGAIN/ошибка = «нет данных»
}

}  // namespace cpm
