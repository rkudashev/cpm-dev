#ifndef CPM_ICLOCK_HPP
#define CPM_ICLOCK_HPP

//=========================================================================//
// ВРЕМЯ                                                                    //
//=========================================================================//
// Монотонные миллисекунды для таймаутов и keep-alive. Интерфейс — чтобы в
// тестах время двигал FakeClock. Реализации: SteadyClock (src/platform/*).

#include <cstdint>

#include "cpm/Types.hpp"

namespace cpm {

class IClock {
 public:
  IClock() = default;
  virtual ~IClock() = default;

  IClock(const IClock &) = delete;
  IClock &operator=(const IClock &) = delete;

  virtual std::uint32_t nowMs() = 0;
  virtual void sleepFor(milliseconds ms) = 0;
};

}  // namespace cpm

#endif  // CPM_ICLOCK_HPP
