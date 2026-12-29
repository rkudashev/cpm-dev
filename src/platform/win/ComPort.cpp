//=========================================================================//
// ПОСЛЕДОВАТЕЛЬНЫЙ ПОРТ — WINDOWS (Win32 Comm API)                         //
//=========================================================================//
// Настройки повторяют оригинальную DLL: 8N1, без управления потоком,
// чтение не блокирует (ReadIntervalTimeout = MAXDWORD), запись — таймаут
// 100 мс на вызов WriteFile. Порт открывается в монопольном режиме.

#include "cpm/ComPort.hpp"

#include <windows.h>

#include <array>

namespace cpm {

namespace {

constexpr std::uint32_t kWriteTimeoutMs = 100;
// '\\.\'
constexpr std::array<char, 4> kDevicePrefix{{'\\', '\\', '.', '\\'}};
constexpr std::size_t kPathCapacity = 4 + kPortNameMax + 1;

// Уже ли имя начинается с '\\.\'.
bool hasDevicePrefix(const char *name) {
  bool same = true;
  for (std::size_t i = 0; i < kDevicePrefix.size() && same; i++) {
    same = name[i] == kDevicePrefix[i];
  }
  return same;
}

// Настроить порт; false — порт не настроен (дескриптор остаётся открытым).
bool configurePort(HANDLE h, std::uint32_t baud) {
  COMMTIMEOUTS tmo{};
  tmo.ReadIntervalTimeout = MAXDWORD;  // ReadFile возвращается немедленно, даже с 0 байт
  tmo.WriteTotalTimeoutConstant = kWriteTimeoutMs;

  DCB dcb{};
  dcb.DCBlength = static_cast<DWORD>(sizeof(dcb));
  bool ok = SetCommTimeouts(h, &tmo) != FALSE && GetCommState(h, &dcb) != FALSE;
  if (ok) {
    dcb.BaudRate = baud;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    ok = SetCommState(h, &dcb) != FALSE;
  }
  return ok;
}

}  // namespace

ComPort::~ComPort() {
  closeHandle();
}

Error ComPort::open(const char *name, std::uint32_t baud) {
  close();
  Error result = Error::OpenFailed;
  const std::size_t nameLen = viewOfCString(name, kPortNameMax).size();
  if (nameLen > 0 && nameLen < kPortNameMax) {
    // "COM5" -> "\\.\COM5": префикс нужен для портов с номером >= 10.
    std::array<char, kPathCapacity> path{};
    std::size_t len = 0;
    if (!hasDevicePrefix(name)) {
      for (std::size_t i = 0; i < kDevicePrefix.size(); i++) {
        path[len] = kDevicePrefix[i];
        len++;
      }
    }
    for (std::size_t i = 0; i < nameLen; i++) {
      path[len] = name[i];
      len++;
    }

    HANDLE h =
        CreateFileA(path.data(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      if (configurePort(h, baud)) {
        // остатки прошлой сессии — не в сборщик кадров
        static_cast<void>(PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR));
        native.handle = h;
        result = Error::None;
      } else {
        CloseHandle(h);
      }
    }
  }
  return result;
}

void ComPort::closeHandle() {
  if (native.handle != INVALID_HANDLE_VALUE) {
    CloseHandle(native.handle);
    native.handle = INVALID_HANDLE_VALUE;
  }
}

void ComPort::close() {
  closeHandle();
}

bool ComPort::isOpen() const {
  return native.handle != INVALID_HANDLE_VALUE;
}

bool ComPort::write(DataView data) {
  std::size_t done = 0;
  bool ok = isOpen();
  bool writing = true;
  while (writing) {
    if (done >= data.size() || !ok) {
      writing = false;
    } else {
      const std::size_t left = data.size() - done;
      DWORD written = 0;
      ok = WriteFile(native.handle, data.slice(done, left).data(), static_cast<DWORD>(left), &written, nullptr) != FALSE;
      if (written == 0) {
        ok = false;
      }
      done += written;
    }
  }
  return ok;
}

std::size_t ComPort::read(std::uint8_t *dst, std::size_t cap) {
  DWORD n = 0;
  if (!isOpen() || ReadFile(native.handle, dst, static_cast<DWORD>(cap), &n, nullptr) == FALSE) {
    n = 0;
  }
  return n;
}

}  // namespace cpm
