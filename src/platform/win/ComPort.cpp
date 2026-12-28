//=========================================================================//
// ПОСЛЕДОВАТЕЛЬНЫЙ ПОРТ — WINDOWS (Win32 Comm API)                         //
//=========================================================================//
// Настройки повторяют оригинальную DLL: 8N1, без управления потоком,
// чтение не блокирует (ReadIntervalTimeout = MAXDWORD), запись — таймаут
// 100 мс на вызов WriteFile. Порт открывается в монопольном режиме.

#include "cpm/ComPort.hpp"

#include <windows.h>

#include <cstring>
#include <string>

namespace cpm {

class ComPort::Impl {
 public:
  HANDLE handle = INVALID_HANDLE_VALUE;
};

ComPort::ComPort() : impl(new Impl) {
}

ComPort::~ComPort() {
  closeHandle();
  delete impl;
}

Error ComPort::open(const std::string &name, uint32_t baud) {
  close();
  if (name.empty())
    return Error::OpenFailed;

  // "COM5" -> "\\.\COM5": префикс нужен для портов с номером >= 10.
  std::string path = name;
  if (path.rfind("\\\\.\\", 0) != 0)
    path = "\\\\.\\" + name;

  HANDLE h =
      CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE)
    return Error::OpenFailed;

  COMMTIMEOUTS tmo;
  std::memset(&tmo, 0, sizeof(tmo));
  tmo.ReadIntervalTimeout = MAXDWORD;  // ReadFile возвращается немедленно, даже с 0 байт
  tmo.WriteTotalTimeoutConstant = 100;
  if (!SetCommTimeouts(h, &tmo)) {
    CloseHandle(h);
    return Error::OpenFailed;
  }

  DCB dcb;
  std::memset(&dcb, 0, sizeof(dcb));
  dcb.DCBlength = sizeof(dcb);
  if (!GetCommState(h, &dcb)) {
    CloseHandle(h);
    return Error::OpenFailed;
  }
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
  if (!SetCommState(h, &dcb)) {
    CloseHandle(h);
    return Error::OpenFailed;
  }

  PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);  // остатки прошлой сессии — не в сборщик кадров
  impl->handle = h;
  return Error::None;
}

void ComPort::closeHandle() {
  if (impl->handle != INVALID_HANDLE_VALUE) {
    CloseHandle(impl->handle);
    impl->handle = INVALID_HANDLE_VALUE;
  }
}

void ComPort::close() {
  closeHandle();
}

bool ComPort::isOpen() const {
  return impl->handle != INVALID_HANDLE_VALUE;
}

bool ComPort::write(const uint8_t *data, size_t len) {
  size_t done = 0;
  while (done < len) {
    DWORD written = 0;
    if (!WriteFile(impl->handle, data + done, static_cast<DWORD>(len - done), &written, nullptr))
      return false;
    if (written == 0)
      return false;
    done += written;
  }
  return true;
}

size_t ComPort::read(uint8_t *dst, size_t cap) {
  DWORD n = 0;
  if (!ReadFile(impl->handle, dst, static_cast<DWORD>(cap), &n, nullptr))
    return 0;
  return n;
}

}  // namespace cpm
