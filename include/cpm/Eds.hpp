#ifndef CPM_EDS_HPP
#define CPM_EDS_HPP

//=========================================================================//
// EDS-ФАЙЛ                                                                 //
//=========================================================================//
// Чтение EDS-файла узла (стандартный INI-подобный формат CANopen: секции
// [xxxx], [xxxxsubn], ключи слева, значения справа). Используется
// Master::configureFromEds. Значения с $NODEID разворачиваются под узел.
// Синтаксис: hex с префиксом 0x, иначе десятичное; суффикс после '+' к
// $NODEID прибавляется (формы "$NODEID+0x600", "0x600+$NODEID" и др.).

#include <map>
#include <string>

#include "cpm/Types.hpp"

namespace cpm {

class EdsFile {
 public:
  EdsFile() = default;

  // Разобрать текст EDS. valid() == false — текст пуст или секций нет.
  static EdsFile parse(const std::string &text, NodeId node);
  // Прочитать файл с диска. valid() == false — не прочитан или пуст.
  static EdsFile load(const std::string &path, NodeId node);

  bool valid() const {
    return valid_;
  }
  NodeId node() const {
    return node_;
  }

  // Значение ключа секции (без кавычек и комментария). false — нет секции/ключа.
  bool value(const std::string &section, const std::string &key, std::string &out) const;

  // Значение как число с разворотом $NODEID. false — нет или не разбирается.
  bool number(const std::string &section, const std::string &key, uint32_t &out) const;

 private:
  // <секция> -> <ключ> -> значение; имена в нижнем регистре.
  std::map<std::string, std::map<std::string, std::string>> sections_;
  NodeId node_;
  bool valid_ = false;
};

}  // namespace cpm

#endif  // CPM_EDS_HPP
