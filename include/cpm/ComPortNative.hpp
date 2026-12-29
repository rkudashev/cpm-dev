#ifndef CPM_COMPORTNATIVE_HPP
#define CPM_COMPORTNATIVE_HPP

//=========================================================================//
// ДЕСКРИПТОР ПОРТА ОС                                                       //
//=========================================================================//
// Единственное место, где класс порта зависит от платформы: ComPort хранит
// эту структуру по значению (без new/pimpl), а методы реализованы в
// src/platform/<os>/ComPort.cpp.

#if defined(_WIN32)
#include <windows.h>
#else
#endif

namespace cpm {

struct ComPortNative {
#if defined(_WIN32)
  HANDLE handle = INVALID_HANDLE_VALUE;
#else
  int fd = -1;
#endif
};

}  // namespace cpm

#endif  // CPM_COMPORTNATIVE_HPP
