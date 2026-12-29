#ifndef CPM_STEADYCLOCK_HPP
#define CPM_STEADYCLOCK_HPP

//=========================================================================//
// СИСТЕМНЫЕ МОНОТОННЫЕ МИЛЛИСЕКУНДЫ                                        //
//=========================================================================//

#include "cpm/IClock.hpp"

namespace cpm {

class SteadyClock : public IClock {
 public:
  SteadyClock() = default;
  ~SteadyClock() override = default;

  SteadyClock(const SteadyClock &) = delete;
  SteadyClock &operator=(const SteadyClock &) = delete;

  std::uint32_t nowMs() override final;
  void sleepFor(milliseconds ms) override final;
};

}  // namespace cpm

#endif  // CPM_STEADYCLOCK_HPP
