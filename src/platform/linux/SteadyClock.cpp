//=========================================================================//
// СИСТЕМНОЕ ВРЕМЯ — LINUX                                                  //
//=========================================================================//

#include <errno.h>
#include <time.h>

#include "cpm/SteadyClock.hpp"

namespace cpm {

namespace {

constexpr std::uint64_t kMsPerSec = 1000u;
constexpr std::uint64_t kNsPerMs = 1000000u;

}  // namespace

std::uint32_t SteadyClock::nowMs() {
  struct timespec ts {};
  static_cast<void>(clock_gettime(CLOCK_MONOTONIC, &ts));
  const std::uint64_t ms =
      static_cast<std::uint64_t>(ts.tv_sec) * kMsPerSec + static_cast<std::uint64_t>(ts.tv_nsec) / kNsPerMs;
  return static_cast<std::uint32_t>(ms);
}

void SteadyClock::sleepFor(milliseconds ms) {
  const std::int64_t total = ms.count();
  struct timespec ts {};
  ts.tv_sec = static_cast<time_t>(total / static_cast<std::int64_t>(kMsPerSec));
  ts.tv_nsec = static_cast<long>(total % static_cast<std::int64_t>(kMsPerSec)) * static_cast<long>(kNsPerMs);
  bool sleeping = true;
  while (sleeping) {
    // досыпать остаток после сигнала: nanosleep пишет его обратно в ts
    const int rc = nanosleep(&ts, &ts);
    sleeping = rc == -1 && errno == EINTR;
  }
}

}  // namespace cpm
