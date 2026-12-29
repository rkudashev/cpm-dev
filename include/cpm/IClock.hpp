#ifndef CPM_ICLOCK_HPP
#define CPM_ICLOCK_HPP

/// @file cpm/IClock.hpp
/// @brief Время.
///
/// Монотонные миллисекунды для таймаутов и keep-alive. Интерфейс — чтобы в
/// тестах время двигал FakeClock. Реализации: SteadyClock (src/platform/*).
#include <cstdint>

#include "cpm/Types.hpp"

namespace cpm {

/// Интерфейс монотонного времени.
class IClock {
 public:
  IClock() = default;
  virtual ~IClock() = default;

  IClock(const IClock &) = delete;
  IClock &operator=(const IClock &) = delete;

  /// Монотонные миллисекунды с произвольной точки отсчёта (переполнение допустимо).
  virtual std::uint32_t nowMs() = 0;
  /// Пауза ms миллисекунд (используется только рукопожатием).
  virtual void sleepFor(milliseconds ms) = 0;
};

}  // namespace cpm

#endif  // CPM_ICLOCK_HPP
