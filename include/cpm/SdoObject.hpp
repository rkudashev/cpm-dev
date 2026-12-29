#ifndef CPM_SDOOBJECT_HPP
#define CPM_SDOOBJECT_HPP

//=========================================================================//
// ОБЪЕКТ СЛОВАРЯ SDO (УРОВЕНЬ 4)                                           //
//=========================================================================//
// Лёгкий дескриптор: узел + индекс/сабиндекс. Создаётся Node::sdo().
//
// Чтение: expedited-ответы и сегментированные (до kSdoDataMax байт)
// возвращаются одним блоком — сегменты и запрос ':' 02 22 node — внутри Link.
// SDO-abort -> Request::error() == Error::Aborted, 4 байта кода в data().
//
// Запись: до kMaxSdoWrite байт (лимит кадра LEN <= 255); сегментированная
// запись в протоколе не описана.

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Link.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

// Буфер результата SdoObject::read.
using SdoData = FixedArray<std::uint8_t, kSdoDataMax>;

class SdoObject {
 public:
  SdoObject(Master &master, NodeId node, ObjectIndex index);

  ObjectIndex index() const {
    return obj;
  }
  NodeId node() const {
    return nodeId;
  }

  // out заполняется при успешном завершении запроса; должен жить до готовности.
  Request &read(SdoData &out);
  Request &write(DataView data);
  Request &abort(std::uint32_t code);

 private:
  Master &master;
  NodeId nodeId;
  ObjectIndex obj;
};

}  // namespace cpm

#endif  // CPM_SDOOBJECT_HPP
