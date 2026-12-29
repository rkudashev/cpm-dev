#ifndef CPM_COMPORTNATIVE_HPP
#define CPM_COMPORTNATIVE_HPP

/// @file cpm/ComPortNative.hpp
/// @brief Дескриптор порта операционной системы.
///
/// Единственное место, где класс порта зависит от платформы: ComPort хранит
/// эту структуру по значению (без new/pimpl), а методы реализованы в
/// src/platform/{win,linux}/ComPort.cpp.

#if defined(_WIN32)
#include <windows.h>
#else
#endif

namespace cpm {

/// Дескриптор открытого порта: HANDLE на Windows, fd на Linux.
struct ComPortNative {
#if defined(_WIN32)
  HANDLE handle = INVALID_HANDLE_VALUE;
#else
  int fd = -1;
#endif
};

}  // namespace cpm

#endif  // CPM_COMPORTNATIVE_HPP
