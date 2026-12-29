#ifndef CPM_ITRACER_HPP
#define CPM_ITRACER_HPP

//=========================================================================//
// ТРАССИРОВКА ЛИНИИ                                                        //
//=========================================================================//
// Необязательный приёмник всего, что канал пишет в порт и читает из него:
// байты как есть, до сборки кадров. Нужен для отладки на реальном железе
// (сравнение с записями трафика) без правки ядра. Link вызывает onFrame()
// прямо в момент обращения к порту — из потока, где идёт poll(); запись
// трассировки должна быть быстрой и не звать канал обратно.

#include "cpm/Buffer.hpp"

namespace cpm {

class ITracer {
 public:
  ITracer() = default;
  virtual ~ITracer() = default;

  ITracer(const ITracer &) = delete;
  ITracer &operator=(const ITracer &) = delete;

  // outgoing = true — байты записаны в порт; false — прочитаны из порта.
  virtual void onFrame(bool outgoing, DataView bytes) = 0;
};

}  // namespace cpm

#endif  // CPM_ITRACER_HPP
