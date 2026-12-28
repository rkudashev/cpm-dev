//=========================================================================//
// СИСТЕМНОЕ ВРЕМЯ — WINDOWS                                                //
//=========================================================================//

#include <windows.h>

#include "cpm/SteadyClock.hpp"

namespace cpm {

uint32_t SteadyClock::nowMs() {
  return static_cast<uint32_t>(GetTickCount64());
}

void SteadyClock::sleepFor(milliseconds ms) {
  if (ms.count() > 0)
    Sleep(static_cast<DWORD>(ms.count()));
}

}  // namespace cpm
