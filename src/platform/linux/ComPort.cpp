//=========================================================================//
// ПОСЛЕДОВАТЕЛЬНЫЙ ПОРТ — LINUX (termios)                                  //
//=========================================================================//
// Имя порта — путь устройства ("/dev/ttyUSB0", "/dev/ttyACM0"). Чистое
// число N маппится в /dev/ttyS(N-1) — как нумерация COM-портов оригинальной
// DLL. 8N1, raw, без управления потоком; read() не блокирует (O_NONBLOCK,
// VMIN = VTIME = 0). Write-таймаута в termios нет — частичная запись
// дозывается циклом.

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdint>

#include "cpm/ComPort.hpp"

namespace cpm {

namespace {

constexpr std::array<char, 10> kSerialPrefix{{'/', 'd', 'e', 'v', '/', 't', 't', 'y', 'S', '\0'}};
constexpr std::uint32_t kDecimalBase = 10u;
constexpr std::size_t kPathCapacity = kSerialPrefix.size() + kPortNameMax + 1;

speed_t baudConstant(std::uint32_t baud) {
  speed_t result = 0;
  switch (baud) {
    case 9600:
      result = B9600;
      break;
    case 19200:
      result = B19200;
      break;
    case 38400:
      result = B38400;
      break;
    case 57600:
      result = B57600;
      break;
    case 115200:
      result = B115200;
      break;
    case 230400:
      result = B230400;
      break;
    case 460800:
      result = B460800;
      break;
    case 921600:
      result = B921600;
      break;
    default:
      break;  // скорость вне таблицы — 0, порт не открывается
  }
  return result;
}

// Чистое ли число name (1..N цифр); value — его значение.
bool parseNumber(const char *name, std::size_t len, std::uint32_t &value) {
  bool numeric = len > 0;
  std::uint32_t v = 0;
  for (std::size_t i = 0; i < len && numeric; i++) {
    numeric = name[i] >= '0' && name[i] <= '9';
    if (numeric) {
      v = v * kDecimalBase + static_cast<std::uint32_t>(name[i]) - static_cast<std::uint32_t>('0');
    }
  }
  value = v;
  return numeric;
}

// "/dev/ttyS" + десятичное число.
void buildSerialPath(std::array<char, kPathCapacity> &path, std::uint32_t number) {
  std::array<char, kPathCapacity> digits{};
  std::size_t n = 0;
  std::uint32_t v = number;
  bool converting = true;
  while (converting) {
    digits[n] = static_cast<char>(static_cast<std::uint32_t>('0') + v % kDecimalBase);
    n++;
    v /= kDecimalBase;
    converting = v > 0;
  }
  std::size_t len = 0;
  for (std::size_t i = 0; i < kSerialPrefix.size() - 1; i++) {
    path[len] = kSerialPrefix[i];
    len++;
  }
  for (std::size_t i = 0; i < n; i++) {
    path[len] = digits[n - 1 - i];
    len++;
  }
  for (std::size_t i = len; i < path.size(); i++) {
    path[i] = '\0';
  }
}

}  // namespace

ComPort::~ComPort() {
  closeHandle();
}

Error ComPort::open(const char *name, std::uint32_t baud) {
  close();
  const speed_t speed = baudConstant(baud);
  const std::size_t nameLen = viewOfCString(name, kPortNameMax).size();
  Error result = Error::OpenFailed;
  if (nameLen > 0 && nameLen < kPortNameMax && speed != 0) {
    std::uint32_t number = 0;
    std::array<char, kPathCapacity> path{};
    const char *pathPtr = name;
    if (parseNumber(name, nameLen, number) && number >= 1 && number <= 99) {
      buildSerialPath(path, number - 1);
      pathPtr = path.data();
    }

    const int fd = ::open(pathPtr, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd >= 0) {
      struct termios tio {};
      bool ok = tcgetattr(fd, &tio) == 0;
      if (ok) {
        cfmakeraw(&tio);
        static_cast<void>(cfsetispeed(&tio, speed));
        static_cast<void>(cfsetospeed(&tio, speed));
        tio.c_cflag |= CLOCAL | CREAD;
        tio.c_cc[VMIN] = 0;
        tio.c_cc[VTIME] = 0;
        ok = tcsetattr(fd, TCSANOW, &tio) == 0;
      }
      if (ok) {
        static_cast<void>(tcflush(fd, TCIOFLUSH));  // остатки прошлой сессии — не в сборщик кадров
        native.fd = fd;
        result = Error::None;
      } else {
        static_cast<void>(::close(fd));
      }
    }
  }
  return result;
}

void ComPort::closeHandle() {
  if (native.fd >= 0) {
    static_cast<void>(::close(native.fd));
    native.fd = -1;
  }
}

void ComPort::close() {
  closeHandle();
}

bool ComPort::isOpen() const {
  return native.fd >= 0;
}

bool ComPort::write(DataView data) {
  std::size_t done = 0;
  bool ok = isOpen();
  bool writing = true;
  while (writing) {
    if (done >= data.size()) {
      writing = false;
    } else {
      const std::size_t left = data.size() - done;
      const ssize_t n = ::write(native.fd, data.slice(done, left).data(), left);
      if (n < 0) {
        // EINTR — повторить запись остатка; другая ошибка — провал
        ok = errno == EINTR;
        writing = ok;
      } else {
        ok = n > 0;
        done += static_cast<std::size_t>(n);
        writing = ok;
      }
    }
  }
  return ok;
}

std::size_t ComPort::read(std::uint8_t *dst, std::size_t cap) {
  const ssize_t n = isOpen() ? ::read(native.fd, dst, cap) : 0;
  return n > 0 ? static_cast<std::size_t>(n) : 0;  // EAGAIN/ошибка = «нет данных»
}

}  // namespace cpm
