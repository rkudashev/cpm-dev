#ifndef CPM_SDOOBJECT_HPP
#define CPM_SDOOBJECT_HPP

//=========================================================================//
// ОБЪЕКТ СЛОВАРЯ SDO (УРОВЕНЬ 4)                                           //
//=========================================================================//
// Лёгкий дескриптор: узел + индекс/сабиндекс. Создаётся Node::sdo().
//
// Чтение: expedited-ответы и сегментированные (до LinkOptions::maxSegmentedSize)
// возвращаются одним блоком — сегменты и запрос ':' 02 22 node — внутри Link.
// SDO-abort -> Request::error() == Error::Aborted, 4 байта кода в data().
//
// Запись: до 248 байт (лимит кадра LEN <= 255); сегментированная запись в
// протоколе не описана.

#include "cpm/Request.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

class SdoObject {
 public:
  SdoObject(Master &master, NodeId node, ObjectIndex index);

  ObjectIndex index() const {
    return index_;
  }
  NodeId node() const {
    return node_;
  }

  // out заполняется при завершении запроса; должен жить до готовности.
  Request &read(Bytes &out);
  Request &write(const Bytes &data);
  Request &abort(uint32_t code);

 private:
  Master &master_;
  NodeId node_;
  ObjectIndex index_;
};

}  // namespace cpm

#endif  // CPM_SDOOBJECT_HPP
