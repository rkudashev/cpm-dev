//=========================================================================//
// СИСТЕМНОЕ ВРЕМЯ — LINUX                                                  //
//=========================================================================//

#include <errno.h>
#include <time.h>

#include "cpm/SteadyClock.hpp"

namespace cpm {

uint32_t SteadyClock::nowMs() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint32_t>(ts.tv_sec * 1000u + static_cast<uint32_t>(ts.tv_nsec / 1000000L));
}

void SteadyClock::sleepFor(milliseconds ms) {
  struct timespec ts;
  ts.tv_sec = static_cast<time_t>(ms.count() / 1000);
  ts.tv_nsec = static_cast<long>(ms.count() % 1000) * 1000000L;
  while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
    ;  // досыпать остаток после сигнала
}

}  // namespace cpm
