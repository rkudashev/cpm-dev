#ifndef CPM_SDOOBJECT_HPP
#define CPM_SDOOBJECT_HPP

/// @file cpm/SdoObject.hpp
/// @brief Объект словаря SDO.
///
/// Лёгкий дескриптор: узел + индекс/сабиндекс. Создаётся Node::sdo().
///
/// Чтение: expedited-ответы и сегментированные (до kSdoDataMax байт)
/// возвращаются одним блоком — сегменты и запрос ':' 02 22 node — внутри Link.
/// SDO-abort -> Request::error() == Error::Aborted, 4 байта кода в data().
///
/// Запись: до kMaxSdoWrite байт (лимит кадра LEN <= 255); сегментированная
/// запись в протоколе не описана.

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Link.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

/// Буфер результата SdoObject::read (ёмкость kSdoDataMax).
using SdoData = FixedArray<std::uint8_t, kSdoDataMax>;

/// Запись объектного словаря узла (дескриптор: Master + узел + индекс).
class SdoObject {
 public:
  SdoObject(Master &master, NodeId node, ObjectIndex index);

  /// Индекс и сабиндекс объекта.
  ObjectIndex index() const {
    return obj;
  }

  /// Узел, в котором находится объект.
  NodeId node() const {
    return nodeId;
  }

  /// @brief Прочитать объект (класс 0x10, запросы сегментов — 0x22).
  ///
  /// Результат — request.get(SdoData &).
  Request read();

  /// @brief Записать данные в объект (класс 0x11).
  ///
  /// Больше kMaxSdoWrite байт — готовый запрос с Error::LimitExceeded.
  /// При SDO-abort — Error::Aborted, код — в request.data().
  Request write(DataView data);

  /// @brief Прервать обмен по объекту с кодом abort (класс 0x12).
  Request abort(std::uint32_t code);

 private:
  Master &master;
  NodeId nodeId;
  ObjectIndex obj;
};

}  // namespace cpm

#endif  // CPM_SDOOBJECT_HPP
