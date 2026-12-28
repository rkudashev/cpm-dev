#ifndef CPM_STEADYCLOCK_HPP
#define CPM_STEADYCLOCK_HPP

//=========================================================================//
// СИСТЕМНЫЕ МОНОТОННЫЕ МИЛЛИСЕКУНДЫ                                        //
//=========================================================================//

#include "cpm/Clock.hpp"

namespace cpm {

class SteadyClock : public Clock {
 public:
  uint32_t nowMs() override;
  void sleepFor(milliseconds ms) override;
};

}  // namespace cpm

#endif  // CPM_STEADYCLOCK_HPP
