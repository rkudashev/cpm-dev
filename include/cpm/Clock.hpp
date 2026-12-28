#ifndef CPM_CLOCK_HPP
#define CPM_CLOCK_HPP

//=========================================================================//
// ВРЕМЯ                                                                    //
//=========================================================================//
// Монотонные миллисекунды для таймаутов и keep-alive. Интерфейс — чтобы в
// тестах время двигал FakeClock. Реализации: SteadyClock (src/platform/*).

#include <cstdint>

#include "cpm/Types.hpp"

namespace cpm {

class Clock {
 public:
  Clock() = default;
  virtual ~Clock() = default;

  Clock(const Clock &) = delete;
  Clock &operator=(const Clock &) = delete;

  virtual uint32_t nowMs() = 0;
  virtual void sleepFor(milliseconds ms) = 0;
};

}  // namespace cpm

#endif  // CPM_CLOCK_HPP
