#ifndef CPM_STEADYCLOCK_HPP
#define CPM_STEADYCLOCK_HPP

/// @file cpm/SteadyClock.hpp
/// @brief Системные монотонные миллисекунды.
///
#include "cpm/IClock.hpp"

namespace cpm {

/// Реализация IClock на системных монотонных часах.
class SteadyClock : public IClock {
 public:
  SteadyClock() = default;
  ~SteadyClock() override = default;

  SteadyClock(const SteadyClock &) = delete;
  SteadyClock &operator=(const SteadyClock &) = delete;

  /// @copydoc IClock::nowMs()
  std::uint32_t nowMs() override final;
  /// @copydoc IClock::sleepFor(milliseconds)
  void sleepFor(milliseconds ms) override final;
};

}  // namespace cpm

#endif  // CPM_STEADYCLOCK_HPP
